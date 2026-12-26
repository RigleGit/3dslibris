#include "shared/fixed_layout_perf.h"
// SPDX-License-Identifier: AGPL-3.0-or-later
// MuPDF draw dispatch: screen blit helpers, deferred work pump, DrawCurrentMuPdfView.
// Viewport state management is in mupdf_viewport.cpp.

#include "formats/mupdf/mupdf_preview_policy.h"
#include "formats/mupdf/mupdf_view.h"

#include "book/page.h"
#include "formats/common/fixed_layout_blit_utils.h"
#include "formats/common/fixed_layout_mosaic_config.h"
#include "formats/common/fixed_layout_screen_constants.h"
#include "formats/common/fixed_layout_viewport_utils.h"
#include "settings/prefs.h"
#include "shared/debug_log.h"
#include "ui/text.h"
#include "ui/scoped_text_state.h"

namespace {

static void EnsureMuPdfPageMetrics(Book::MuPdfState *mupdf_state,
                                   int page_index) {
  if (!mupdf_state || !mupdf_state->ctx || !mupdf_state->doc)
    return;
  if (page_index < 0 || page_index >= (int)mupdf_state->page_count)
    return;

  if ((size_t)page_index < mupdf_state->page_metrics_valid.size() &&
      mupdf_state->page_metrics_valid[page_index]) {
    mupdf_state->page_width = mupdf_state->page_width_cache[page_index];
    mupdf_state->page_height = mupdf_state->page_height_cache[page_index];
    return;
  }

  float page_width = mupdf_state->page_width;
  float page_height = mupdf_state->page_height;
  if (!QueryMuPdfPageMetrics(mupdf_state->ctx, mupdf_state->doc, page_index,
                             &page_width, &page_height)) {
    return;
  }

  mupdf_state->page_width = page_width;
  mupdf_state->page_height = page_height;
  if ((size_t)page_index < mupdf_state->page_metrics_valid.size()) {
    mupdf_state->page_width_cache[page_index] = page_width;
    mupdf_state->page_height_cache[page_index] = page_height;
    mupdf_state->page_metrics_valid[page_index] = 1;
  }
}

static void DrawMuPdfLoadFailure(Book *book, Text *ts, int page_index,
                                  bool complex_page) {
  if (!book || !ts)
    return;

  const ScopedTextState saved_state(ts);
  ts->SetStyle(TEXT_STYLE_BROWSER);
  ts->margin.bottom = 0;

  ts->SetScreen(ts->screentop);
  ts->ClearScreen();
  if (complex_page) {
    ts->SetPen(14, 28);
    ts->PrintString("Page too complex");
    ts->SetPen(14, 52);
    ts->PrintString("to render on 3DS.");
    ts->SetPen(14, 84);
    char page_msg[48];
    snprintf(page_msg, sizeof(page_msg), "page %d", page_index + 1);
    ts->PrintString(page_msg);
  } else {
    ts->SetPen(14, 28);
    ts->PrintString("PDF page unavailable");
    ts->SetPen(14, 52);
    char page_msg[48];
    snprintf(page_msg, sizeof(page_msg), "page %d", page_index + 1);
    ts->PrintString(page_msg);
  }

  ts->SetScreen(ts->screenbottom);
  if (!book->DrawBottomGradientBackground())
    ts->ClearScreen();
  else
    ts->MarkScreenDirty(ts->screenbottom);
  if (complex_page) {
    ts->SetPen(12, 22);
    ts->PrintString("Page too complex.");
    ts->SetPen(12, 40);
    ts->PrintString("On your computer:");
    ts->SetPen(12, 58);
    ts->PrintString("simplify the PDF,");
    ts->SetPen(12, 76);
    ts->PrintString("or convert to CBZ");
    ts->SetPen(12, 94);
    ts->PrintString("with JPG images.");
    ts->SetPen(12, 122);
    ts->PrintString("START: back to library");
  } else {
    ts->SetPen(12, 28);
    ts->PrintString("MuPDF preview failed");
    ts->SetPen(12, 48);
    ts->PrintString("L/R: turn page");
    ts->SetPen(12, 68);
    ts->PrintString("START: back to library");
  }
}

} // namespace

int ClampMuPdfPageIndex(int page_index, u16 page_count) {
  if (page_count == 0)
    return 0;
  if (page_index < 0)
    return 0;
  if (page_index >= (int)page_count)
    return (int)page_count - 1;
  return page_index;
}

static bool BlitBitmapCacheViewport(Text *ts, u16 *screen, int logical_height,
                                    int draw_width, int draw_height,
                                    const Book::MuPdfState::BitmapCache &cache,
                                    const pdf_view_utils::NormalizedRect &viewport,
                                    bool high_quality_filter, int dst_x = 0, int dst_y = 0) {
  if (!ts || !screen || !BitmapCacheValid(cache, cache.page) ||
      !cache.PixelData() || cache.PixelCount() == 0)
    return false;

  const float cache_right = cache.left + cache.width;
  const float cache_bottom = cache.top + cache.height;
  if (viewport.left + viewport.width <= cache.left ||
      viewport.top + viewport.height <= cache.top || viewport.left >= cache_right ||
      viewport.top >= cache_bottom) {
    return false;
  }

  const float rel_left =
      std::max(0.0f, (viewport.left - cache.left) / std::max(0.0001f, cache.width));
  const float rel_top =
      std::max(0.0f, (viewport.top - cache.top) / std::max(0.0001f, cache.height));
  const float rel_right =
      std::min(1.0f, (viewport.left + viewport.width - cache.left) /
                         std::max(0.0001f, cache.width));
  const float rel_bottom =
      std::min(1.0f, (viewport.top + viewport.height - cache.top) /
                         std::max(0.0001f, cache.height));
  int crop_x = std::max(0, std::min(cache.bitmap_width - 1,
                                    (int)(rel_left * cache.bitmap_width)));
  int crop_y = std::max(0, std::min(cache.bitmap_height - 1,
                                    (int)(rel_top * cache.bitmap_height)));
  int crop_w = std::max(
      1, std::min(cache.bitmap_width - crop_x,
                  (int)((rel_right - rel_left) * cache.bitmap_width + 0.5f)));
  int crop_h = std::max(
      1, std::min(cache.bitmap_height - crop_y,
                  (int)((rel_bottom - rel_top) * cache.bitmap_height + 0.5f)));

  fixed_layout_blit_utils::BlitRgb565BitmapScaledCrop(
      ts, screen, logical_height, dst_x, dst_y, draw_width, draw_height, cache.PixelData(), cache.PixelCount(),
      cache.bitmap_width, cache.bitmap_height, crop_x, crop_y, crop_w, crop_h,
      high_quality_filter);
  return true;
}

bool Book::HasPendingMuPdfDeferredWork() const {
  if (!IsPdf() || !mupdf_state || !mupdf_state->ctx || !mupdf_state->doc)
    return false;
  return mupdf_state->draw.SharpWaitsForIdle() ||
         mupdf_state->draw.OverviewPending() ||
         MuPdfMosaicWantsIdleWork(mupdf_state);
}

// Pictures made for another screen shape cannot be reused.
static void SyncMuPdfTargets(Book::MuPdfState *mupdf_state,
                             unsigned char orientation, bool wide) {
  if (mupdf_state->wide_top_screen != wide) {
    ResetBitmapCache(&mupdf_state->current_interactive_tile);
    mupdf_state->mosaic.Clear();
    ResetMuPdfRenderFailureState(mupdf_state);
    mupdf_state->wide_top_screen = wide;
  }

  const fixed_layout_screen::TargetDimensions top_dims =
      fixed_layout_screen::TargetDims(orientation, true);
  const fixed_layout_screen::TargetDimensions bottom_dims =
      fixed_layout_screen::TargetDims(orientation, false);
  if (mupdf_state->target_top_width != top_dims.width ||
      mupdf_state->target_top_height != top_dims.height ||
      mupdf_state->target_bottom_width != bottom_dims.width ||
      mupdf_state->target_bottom_height != bottom_dims.height) {
    fixed_layout_viewport_utils::ResetViewportForTargetChange(
        &mupdf_state->viewport, pdf_view_utils::DefaultZoomIndex());
    ResetBitmapCache(&mupdf_state->current_preview);
    ResetBitmapCache(&mupdf_state->current_interactive_tile);
    mupdf_state->mosaic.Clear();
    ResetMuPdfRenderFailureState(mupdf_state);
    mupdf_state->target_top_width = top_dims.width;
    mupdf_state->target_top_height = top_dims.height;
    mupdf_state->target_bottom_width = bottom_dims.width;
    mupdf_state->target_bottom_height = bottom_dims.height;
  }
}

// Makes the overview, or leaves it for idle time. False: the page cannot be
// shown at all.
static bool PrepareMuPdfOverview(Book::MuPdfState *mupdf_state, Text *ts,
                                 int page_index, bool use_mosaic) {
  const mupdf_preview_policy::Action preview_action =
      fixed_layout_mosaic::kDeferPreview
          ? mupdf_preview_policy::Resolve(
                use_mosaic,
                BitmapCacheValid(mupdf_state->current_preview, page_index),
                mupdf_state->draw.HasOverviewFailed(page_index),
                mupdf_state->mosaic.page == page_index &&
                    mupdf_state->mosaic.HasTiles())
          : mupdf_preview_policy::Ensure;
  if (preview_action != mupdf_preview_policy::Ensure) {
    // Present the sharp top screen first: the overview (display list walk at
    // 221x312) is rendered by the idle pump and drawn with a placeholder until
    // then. The complexity gate still runs now.
    const bool allowed = !IsMuPdfPageRenderBlocked(mupdf_state, page_index);
    mupdf_state->draw.SetOverviewPending(
        allowed && preview_action == mupdf_preview_policy::Defer);
    return allowed;
  }
  mupdf_state->draw.SetOverviewPending(false);
  return EnsureCurrentMuPdfPreviewCache(mupdf_state, page_index, ts);
}

static bool DrawMuPdfTopWithGpu(
    Book::MuPdfState *mupdf_state, Text *ts, int page_index, bool use_mosaic,
    bool has_interactive_tile, const pdf_view_utils::NormalizedRect &viewport,
    const pdf_view_utils::PreviewLayout &top_layout) {
  bool gpu_drawn = false;
  if (use_mosaic && !mupdf_state->draw.HasGpuFailed()) {
    mupdf_state->mosaic.reporter = mupdf_state->reporter;
    gpu_drawn = DrawMuPdfMosaic(mupdf_state, ts, page_index, viewport, top_layout);
    // A mosaic that cannot draw hands the page back to the classic raster.
    if (!gpu_drawn)
      mupdf_state->draw.GpuFailed();
  }
  if (!gpu_drawn && has_interactive_tile && !mupdf_state->draw.HasGpuFailed()) {
    Book::MuPdfState::BitmapCache &cache =
        mupdf_state->current_interactive_tile;
    if (cache.gpu.Upload(ts, cache.PixelData(), cache.PixelCount(),
                         cache.bitmap_width, cache.bitmap_height,
                         cache.bitmap_width, cache.generation)) {
      gpu_drawn = fixed_layout_gpu::Queue(
          ts, cache.gpu, {cache.left, cache.top, cache.width, cache.height},
          {viewport.left, viewport.top, viewport.width, viewport.height},
          {(float)top_layout.x, (float)top_layout.y, (float)top_layout.width,
           (float)top_layout.height});
      if (gpu_drawn) {
        std::vector<u16>().swap(cache.pixels);
        cache.native_pixels.reset();
      } else {
        cache.gpu.Reset();
        if (!cache.PixelData() || !cache.PixelCount()) {
          ResetBitmapCache(&cache);
          EnsureCurrentMuPdfInteractiveTile(mupdf_state, page_index);
        }
        // Reset/reconstruction clears render failures. Latch this queue failure
        // afterwards so a retained fallback cannot retry on every pan.
        mupdf_state->draw.GpuFailed();
      }
    }
  }
  return gpu_drawn;
}

// Best picture at hand: the sharp one, else the overview enlarged.
static void DrawMuPdfTopWithCpu(
    Book::MuPdfState *mupdf_state, Text *ts, int page_index,
    bool has_interactive_tile, const pdf_view_utils::NormalizedRect &viewport,
    const pdf_view_utils::PreviewLayout &top_layout) {
  const bool high_quality_viewport = !mupdf_state->viewport.interaction_active;
  ts->SetScreen(ts->screentop);
  ts->ClearScreen();
  DBG_LOGF_CAT(mupdf_state->reporter, DBG_LEVEL_TRACE, DBG_CAT_RENDER,
               "MUPDF draw: left-screen-blit-begin page=%d "
               "interactive=%d",
               page_index, has_interactive_tile ? 1 : 0);

  bool ok = false;
  if (has_interactive_tile) {
    ok = BlitBitmapCacheViewport(
        ts, ts->screentop, mupdf_state->target_top_height,
        top_layout.width, top_layout.height,
        mupdf_state->current_interactive_tile, viewport,
        high_quality_viewport, top_layout.x, top_layout.y);
  }
  if (!ok && BitmapCacheValid(mupdf_state->current_preview, page_index)) {
    ok = BlitBitmapCacheViewport(
        ts, ts->screentop, mupdf_state->target_top_height,
        top_layout.width, top_layout.height, mupdf_state->current_preview,
        viewport, high_quality_viewport, top_layout.x, top_layout.y);
  }
  if (!ok) {
    ts->SetPen(18, 28);
    ts->PrintString("MuPDF render unavailable");
  }
}

static void DrawMuPdfOverview(Book *book, Book::MuPdfState *mupdf_state,
                              Text *ts, int page_index, bool wide,
                              const pdf_view_utils::NormalizedRect &viewport) {
  // Until the deferred overview exists, lay the frame out from page geometry.
  const bool preview_ready =
      BitmapCacheValid(mupdf_state->current_preview, page_index);
  const float preview_source_width = std::max(
      1.0f, preview_ready ? (float)mupdf_state->current_preview.bitmap_width
                          : mupdf_state->page_width);
  const float preview_source_height = std::max(
      1.0f, preview_ready ? (float)mupdf_state->current_preview.bitmap_height
                          : mupdf_state->page_height);
  const pdf_view_utils::PreviewLayout preview_layout =
      pdf_view_utils::ComputePreviewLayoutInBounds(
          preview_source_width, preview_source_height, kPdfPreviewPadding,
          kPdfPreviewPadding,
          mupdf_state->target_bottom_width - 2 * kPdfPreviewPadding,
          mupdf_state->target_bottom_height - 2 * kPdfPreviewPadding);
  const int viewport_x = preview_layout.x +
                         (int)(std::max(0.0f, viewport.left) * preview_layout.width + 0.5f);
  const int viewport_y = preview_layout.y +
                         (int)(std::max(0.0f, viewport.top) * preview_layout.height + 0.5f);
  const int viewport_w = std::max(
      1, (int)(std::min(1.0f, viewport.width) * preview_layout.width + 0.5f));
  const int viewport_h = std::max(
      1, (int)(std::min(1.0f, viewport.height) * preview_layout.height + 0.5f));
  const fixed_layout_preview_panel::Rect viewport_rect = {
      viewport_x, viewport_y, viewport_w, viewport_h};
  fixed_layout_preview_panel::Draw(
      book, ts, &mupdf_state->preview_panel,
      mupdf_state->current_preview.PixelData(),
      mupdf_state->current_preview.PixelCount(),
      mupdf_state->current_preview.bitmap_width,
      mupdf_state->current_preview.bitmap_height,
      page_index, mupdf_state->viewport.zoom_index, wide,
      preview_layout, viewport_rect);
}

void Book::DrawCurrentMuPdfView(Text *ts) {
  if (!ts || !IsPdf())
    return;
  if (!mupdf_state || !mupdf_state->ctx || !mupdf_state->doc || mupdf_state->page_count == 0)
    return;

  const bool wide = ts->IsWideTopScreenActive();
  SyncMuPdfTargets(mupdf_state, (unsigned char)GetOrientation(), wide);

  const int page_index = ClampMuPdfPageIndex(position, mupdf_state->page_count);
  position = page_index;
  fixed_perf::BeginView(mupdf_state->doc, "PDF", GetFileName(), page_index,
                       mupdf_state->viewport.zoom_index,
                       mupdf_state->target_top_width, mupdf_state->target_top_height);
  const uint64_t perf_draw_start = fixed_perf::Now();
  uint64_t perf_phase = perf_draw_start;
  DBG_LOGF_CAT(GetStatusReporter(), DBG_LEVEL_TRACE, DBG_CAT_RENDER,
               "MUPDF draw: enter page=%d page_count=%u zoom=%d doc_kind=%d",
               page_index, (unsigned)mupdf_state->page_count,
               mupdf_state->viewport.zoom_index, (int)mupdf_state->document_kind);

  if (mupdf_state->current_preview.page != page_index)
    ResetBitmapCache(&mupdf_state->current_preview);
  if (mupdf_state->current_interactive_tile.page != page_index)
    ResetBitmapCache(&mupdf_state->current_interactive_tile);

  EnsureMuPdfPageMetrics(mupdf_state, page_index);
  DBG_LOGF_CAT(GetStatusReporter(), DBG_LEVEL_TRACE, DBG_CAT_RENDER,
               "MUPDF draw: after-metrics page=%d size=(%.2f,%.2f)",
               page_index, (double)mupdf_state->page_width,
               (double)mupdf_state->page_height);
  DBG_LOGF_CAT(GetStatusReporter(), DBG_LEVEL_TRACE, DBG_CAT_RENDER,
               "MUPDF draw: preview-cache-begin page=%d", page_index);

  fixed_perf::ViewStage("pdf.prepare", fixed_perf::Now() - perf_phase);
  perf_phase = fixed_perf::Now();
  if (!BitmapCacheValid(mupdf_state->current_preview, page_index))
    mupdf_state->preview_panel.valid = false;
  const bool use_mosaic = UseMuPdfMosaic(mupdf_state);
  if (!use_mosaic && mupdf_state->mosaic.HasTiles())
    mupdf_state->mosaic.Clear();
  const bool preview_ok =
      PrepareMuPdfOverview(mupdf_state, ts, page_index, use_mosaic);
  fixed_perf::ViewStage("pdf.ensure_preview", fixed_perf::Now() - perf_phase,
                        preview_ok ? 1 : 0);
  if (!preview_ok) {
    mupdf_state->preview_panel.valid = false;
    IStatusReporter *reporter = GetStatusReporter();
    if (reporter) {
      DBG_LOGF_CAT(reporter, DBG_LEVEL_WARN, DBG_CAT_RENDER,
                   "MuPDF preview failed page=%d page_count=%u doc_kind=%d",
                   page_index, (unsigned)mupdf_state->page_count,
                   (int)mupdf_state->document_kind);
    }
    const bool complex_page =
        (mupdf_state->page_too_complex_for_device == page_index);
    DrawMuPdfLoadFailure(this, ts, page_index, complex_page);
    return;
  }

  DBG_LOGF_CAT(GetStatusReporter(), DBG_LEVEL_TRACE, DBG_CAT_RENDER,
               "MUPDF draw: preview-cache-done page=%d bmp=%dx%d", page_index,
               mupdf_state->current_preview.bitmap_width,
               mupdf_state->current_preview.bitmap_height);

  perf_phase = fixed_perf::Now();
  EnsureCurrentMuPdfInteractiveTile(mupdf_state, page_index, ts);

  fixed_perf::ViewStage("pdf.ensure_interactive", fixed_perf::Now() - perf_phase);
  perf_phase = fixed_perf::Now();
  pdf_view_utils::NormalizedRect viewport = ComputeCurrentMuPdfViewport(mupdf_state);
  mupdf_state->viewport.center_x = viewport.left + viewport.width * 0.5f;
  mupdf_state->viewport.center_y = viewport.top + viewport.height * 0.5f;
  const pdf_view_utils::PreviewLayout top_layout =
      pdf_view_utils::ComputePreviewLayout(
          mupdf_state->page_width * viewport.width,
          mupdf_state->page_height * viewport.height,
          mupdf_state->target_top_width, mupdf_state->target_top_height);
  const bool has_interactive_tile =
      BitmapCacheValid(mupdf_state->current_interactive_tile, page_index);
  const ScopedTextState saved_state(ts);
  ts->SetStyle(TEXT_STYLE_BROWSER);
  ts->margin.bottom = 0;

  fixed_perf::ViewStage("pdf.view_setup", fixed_perf::Now() - perf_phase);
  perf_phase = fixed_perf::Now();
  const bool gpu_drawn =
      DrawMuPdfTopWithGpu(mupdf_state, ts, page_index, use_mosaic,
                          has_interactive_tile, viewport, top_layout);
  if (!gpu_drawn)
    DrawMuPdfTopWithCpu(mupdf_state, ts, page_index, has_interactive_tile,
                        viewport, top_layout);
  fixed_perf::ViewStage("pdf.blit_main", fixed_perf::Now() - perf_phase);
  perf_phase = fixed_perf::Now();
  DrawMuPdfOverview(this, mupdf_state, ts, page_index, wide, viewport);
  fixed_perf::ViewStage("pdf.preview_panel", fixed_perf::Now() - perf_phase);
  perf_phase = fixed_perf::Now();
  fixed_perf::ViewStage("pdf.overlay", fixed_perf::Now() - perf_phase);
  fixed_perf::ViewStage("pdf.draw_total", fixed_perf::Now() - perf_draw_start);
  fixed_perf::Drawn(has_interactive_tile || gpu_drawn ? 2 : 1);
  DBG_LOGF_CAT(GetStatusReporter(), DBG_LEVEL_TRACE, DBG_CAT_RENDER,
               "MUPDF draw: end page=%d", page_index);
}

bool Book::PumpDeferredMuPdfWork() {
  if (!IsPdf() || !mupdf_state || !mupdf_state->ctx || !mupdf_state->doc)
    return false;
  // Input is idle. The caller redraws, and that draw owns the GPU text context
  // needed to rasterize straight to a texture.
  if (mupdf_state->draw.ReleaseSharp())
    return true;
  const int page = ClampMuPdfPageIndex(position, mupdf_state->page_count);
  // Order: sharp visible tiles (the draw owns them) > overview > margin tiles.
  const bool mosaic_work = MuPdfMosaicWantsIdleWork(mupdf_state);
  if (mosaic_work && (mupdf_state->mosaic.visible_pending ||
                      !mupdf_state->draw.OverviewPending())) {
    mupdf_state->mosaic.idle_go = true;
    return true;
  }
  if (mupdf_state->draw.OverviewPending()) {
    mupdf_state->draw.SetOverviewPending(false);
    if (!EnsureCurrentMuPdfPreviewCache(mupdf_state, page))
      mupdf_state->draw.OverviewFailed(page);
    return true;
  }
  return false;
}
