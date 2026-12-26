#include "formats/common/fixed_layout_gpu_upload.h"
#include "shared/fixed_layout_perf.h"
#include "book/book.h"
#include "formats/cbz/cbz_state.h"
#include "formats/cbz/cbz_archive.h"
#include "formats/cbz/cbz_decode.h"
#include "formats/cbz/cbz_worker.h"
#include "formats/djvu/djvu_document.h"
#include "formats/common/format_limits.h"
#include "formats/common/fixed_layout_blit_utils.h"
#include "formats/common/fixed_layout_preview_constants.h"
#include "formats/common/fixed_layout_screen_constants.h"
#include "formats/common/fixed_layout_viewport_utils.h"
#include "formats/common/pdf_view_utils.h"
#include "settings/prefs.h"
#include "shared/debug_runtime_mode.h"
#include "ui/text.h"
#include "shared/debug_log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

static const u32 kCbzInteractiveDeferredDelayMs = 180;
static const u32 kCbzPreloadDeferredDelayMs = 600;

inline bool CbzSourceRenderable(const Book::CbzState::PageBitmap &page_bitmap,
                           int page_index, int zoom_index,
                           int target_width, int target_height) {
  if (page_bitmap.page != page_index || page_bitmap.bitmap.width <= 0 ||
      page_bitmap.bitmap.height <= 0 || (page_bitmap.bitmap.pixels.empty() &&
          !page_bitmap.gpu.Matches(page_bitmap.generation)))
    return false;
  // A successful memory fallback is the best available source for the request.
  // Keep it resident rather than retrying the same decode or duplicating it.
  if (page_bitmap.zoom_index >= zoom_index ||
      page_bitmap.requested_zoom_index >= zoom_index)
    return true;
  if (page_bitmap.original_width <= 0 || page_bitmap.original_height <= 0 ||
      target_width <= 0 || target_height <= 0)
    return false;

  // JPEG subsampling can return more pixels than the requested zoom needs.
  // Reuse them only if BOTH dimensions cover the new target; never require
  // more than the original image contains. Keeping the unrounded target is
  // conservative at fractional boundaries (at worst we decode once more).
  const float fit_scale = std::min(
      (float)target_width / page_bitmap.original_width,
      (float)target_height / page_bitmap.original_height);
  const float scale = std::min(1.0f,
      fit_scale * pdf_view_utils::ZoomForIndex(zoom_index));
  return page_bitmap.bitmap.width >= page_bitmap.original_width * scale &&
         page_bitmap.bitmap.height >= page_bitmap.original_height * scale;
}

inline bool CbzSourceValid(const Book::CbzState::PageBitmap &page_bitmap,
                           int page_index, int zoom_index,
                           int target_width, int target_height) {
  return !page_bitmap.bitmap.pixels.empty() &&
         CbzSourceRenderable(page_bitmap, page_index, zoom_index,
                             target_width, target_height);
}

inline int ClampCbzPageIndex(int page_index, u16 page_count) {
  if (page_count == 0)
    return 0;
  if (page_index < 0)
    return 0;
  if (page_index >= (int)page_count)
    return (int)page_count - 1;
  return page_index;
}

enum CbzWorkerQueueState {
  CBZ_WORKER_IDLE,
  CBZ_WORKER_PENDING,
  CBZ_WORKER_READY_TO_INTEGRATE
};

struct ScopedTextRenderState {
  explicit ScopedTextRenderState(Text *text)
      : ts(text),
        style(text ? text->GetStyle() : 0),
        color_mode(text ? text->GetColorMode() : 0),
        screen(text ? text->GetScreen() : NULL),
        bottom_margin(text ? text->margin.bottom : 0) {}

  ~ScopedTextRenderState() {
    if (!ts)
      return;
    ts->SetStyle(style);
    ts->SetColorMode(color_mode);
    ts->SetScreen(screen);
    ts->margin.bottom = bottom_margin;
  }

  Text *ts;
  int style;
  int color_mode;
  u16 *screen;
  int bottom_margin;

private:
  ScopedTextRenderState(const ScopedTextRenderState &);
  ScopedTextRenderState &operator=(const ScopedTextRenderState &);
};

CbzWorkerQueueState GetCbzWorkerQueueState(
    const Book::CbzState *cbz_state) {
  if (!cbz_state || !cbz_state->worker)
    return CBZ_WORKER_IDLE;

  const bool job_pending =
      __atomic_load_n(&cbz_state->worker->job_pending, __ATOMIC_ACQUIRE);

  if (job_pending)
    return CBZ_WORKER_PENDING;

  if (cbz_state->worker->job_submitted)
    return CBZ_WORKER_READY_TO_INTEGRATE;

  return CBZ_WORKER_IDLE;
}

void ResetCbzPageBitmap(Book::CbzState::PageBitmap *page_bitmap) {
  if (!page_bitmap)
    return;
  page_bitmap->gpu.Reset();
  ++page_bitmap->generation;
  page_bitmap->page = -1;
  page_bitmap->zoom_index = -1;
  page_bitmap->requested_zoom_index = -1;
  page_bitmap->original_width = 0;
  page_bitmap->original_height = 0;
  page_bitmap->bitmap.width = 0;
  page_bitmap->bitmap.height = 0;
  std::vector<u16>().swap(page_bitmap->bitmap.pixels);
}

bool DecodeCbzPageImageWithFallback(const std::vector<unsigned char> &bytes,
                                    int preferred_zoom_index,
                                    int target_width, int target_height,
                                    CbzDecodedPage *decoded,
                                    int *used_zoom_index,
                                    fz_context **decode_context,
                                    const raster_image::Rgb8Sink *sink = NULL) {
  if (!decoded)
    return false;
  for (int try_zoom = preferred_zoom_index; try_zoom >= 0; --try_zoom) {
    if (DecodeCbzPageImageWithContext(bytes, try_zoom, target_width, target_height,
                                      decoded, decode_context, sink)) {
      if (used_zoom_index)
        *used_zoom_index = try_zoom;
      return true;
    }
  }
  if (used_zoom_index)
    *used_zoom_index = -1;
  return false;
}

void DrawCbzLoadFailure(Book *book, Text *ts, int page_index,
                        const std::string &reason, bool djvu) {
  if (!book || !ts)
    return;

  ScopedTextRenderState saved_state(ts);
  ts->SetStyle(TEXT_STYLE_BROWSER);
  ts->margin.bottom = 0;

  ts->SetScreen(ts->screenleft);
  ts->ClearScreen();
  ts->SetPen(14, 28);
  ts->PrintString(djvu ? "DjVu page unavailable" : "CBZ page unavailable");
  ts->SetPen(14, 52);
  char page_msg[48];
  snprintf(page_msg, sizeof(page_msg), "page %d", page_index + 1);
  ts->PrintString(page_msg);

  ts->SetScreen(ts->screenright);
  if (!book->DrawBottomGradientBackground())
    ts->ClearScreen();
  else
    ts->MarkScreenDirty(ts->screenright);
  ts->SetPen(12, 28);
  ts->PrintString("image decode failed");
  ts->SetPen(12, 48);
  ts->PrintString("use L/R or B to leave");
  if (!reason.empty()) {
    ts->SetPen(12, 72);
    ts->PrintString(reason.c_str());
  }
}

pdf_view_utils::NormalizedRect ComputeCurrentCbzViewport(
    const Book::CbzState *cbz_state) {
  return pdf_view_utils::ComputeViewportRect(
      cbz_state ? cbz_state->page_width : 1.0f,
      cbz_state ? cbz_state->page_height : 1.0f,
      cbz_state ? pdf_view_utils::ZoomForIndex(cbz_state->viewport.zoom_index) : 1.0f,
      (float)(cbz_state ? cbz_state->target_top_width
                       : fixed_layout_screen::kTopScreenWidth),
      (float)(cbz_state ? cbz_state->target_top_height
                       : fixed_layout_screen::kTopScreenHeight),
      cbz_state ? cbz_state->viewport.center_x : 0.5f,
      cbz_state ? cbz_state->viewport.center_y : 0.5f);
}

bool PromoteCbzAdjacentSlotIfMatching(Book::CbzState *cbz_state,
                                      int page_index) {
  if (!cbz_state)
    return false;

  Book::CbzState::AdjacentSlot *slot = NULL;
  if (cbz_state->prev_slot.page == page_index)
    slot = &cbz_state->prev_slot;
  else if (cbz_state->next_slot.page == page_index)
    slot = &cbz_state->next_slot;
  if (!slot)
    return false;

  ResetCbzPageBitmap(&cbz_state->current_source);
  ResetCbzBitmapCache(&cbz_state->current_preview);
  ResetCbzBitmapCache(&cbz_state->current_interactive);
  cbz_state->page_width = std::max(1.0f, slot->page_width);
  cbz_state->page_height = std::max(1.0f, slot->page_height);
  cbz_state->current_preview = slot->preview;
  cbz_state->current_interactive = slot->interactive;
  ResetCbzAdjacentSlot(slot);
  cbz_state->preload_pending = false;
  return true;
}

bool EnsureCbzSourceLoaded(Book::CbzState *cbz_state, int page_index,
                           int zoom_index, Text *gpu_text = NULL) {
  if (!cbz_state || page_index < 0 || page_index >= (int)cbz_state->entries.size())
    return false;
  if (cbz_state->failed_page == page_index)
    return false;
  if (CbzSourceValid(cbz_state->current_source, page_index, zoom_index,
                     cbz_state->target_top_width, cbz_state->target_top_height)) {
    if (zoom_index > cbz_state->current_source.zoom_index) {
      const CbzBitmap &bitmap = cbz_state->current_source.bitmap;
      fixed_perf::Record(&cbz_state->entries, page_index, zoom_index,
                         "cbz.reuse_source", 0, 1,
                         bitmap.pixels.size() * sizeof(u16),
                         bitmap.width, bitmap.height);
    }
    return true;
  }

  fixed_perf::Timer perf_read(&cbz_state->entries, page_index, zoom_index, "cbz.read_zip");
  std::vector<unsigned char> bytes;
  // DjVu pages are decoded from the open document, not read from an archive.
  if (!cbz_state->djvu &&
      !cbz_state->archive_reader.Read(cbz_state->archive_path,
                                cbz_state->entries[(size_t)page_index], &bytes,
                                format_limits::kMaxCbzPageEntryBytes)) {
    perf_read.End(0);
    cbz_state->last_error = GetLastCbzArchiveError();
    cbz_state->failed_page = page_index;
    return false;
  }

  perf_read.End(1, bytes.size());
  fixed_perf::Timer perf_decode(&cbz_state->entries, page_index, zoom_index, "cbz.decode");
  CbzDecodedPage decoded;
  int used_zoom_index = -1;
  const bool make_preview = !CbzPreviewCacheValid(cbz_state->current_preview, page_index);
  fixed_layout_gpu::DecodedUpload upload(gpu_text, cbz_state->current_source.generation + 1,
      make_preview ? cbz_state->target_bottom_width - 2 * fixed_layout_preview::kPadding : 0,
      make_preview ? cbz_state->target_bottom_height - 2 * fixed_layout_preview::kPadding : 0,
      &cbz_state->current_source.gpu);
  const auto sink = upload.Sink();
  // At low zoom, a JPEG decoded close to the displayed size makes fine comic
  // text blurry. Keep the synchronous source at least at the 2x-fit preset;
  // the existing fallback still permits smaller decodes if one fails.
  const int decode_zoom_index = debug_runtime::ForceSynchronousCbzDecode()
                                    ? std::max(zoom_index, 4)
                                    : zoom_index;
  const bool decoded_ok =
      cbz_state->djvu
          ? DecodeDjvuPage(cbz_state->djvu, page_index, decode_zoom_index,
                           cbz_state->target_top_width,
                           cbz_state->target_top_height, &decoded,
                           &used_zoom_index)
          : DecodeCbzPageImageWithFallback(
                bytes, decode_zoom_index, cbz_state->target_top_width,
                cbz_state->target_top_height, &decoded, &used_zoom_index,
                &cbz_state->decode_context,
                gpu_text && debug_runtime::ForceSynchronousCbzDecode() ? &sink
                                                                       : NULL);
  if (!decoded_ok) {
    perf_decode.End(0, bytes.size());
    cbz_state->last_error = cbz_state->djvu ? cbz_state->djvu->LastError()
                                            : GetLastCbzDecodeError();
    cbz_state->failed_page = page_index;
    return false;
  }

  perf_decode.End(1, bytes.size(), decoded.source_bitmap.width, decoded.source_bitmap.height);
  cbz_state->failed_page = -1;
  cbz_state->logged_failed_page = -1;
  cbz_state->last_error.clear();
  ResetCbzPageBitmap(&cbz_state->current_source);
  cbz_state->current_source.page = page_index;
  cbz_state->current_source.zoom_index = used_zoom_index;
  cbz_state->current_source.requested_zoom_index = decode_zoom_index;
  cbz_state->current_source.original_width = decoded.original_width;
  cbz_state->current_source.original_height = decoded.original_height;
  cbz_state->current_source.bitmap.width = decoded.source_bitmap.width;
  cbz_state->current_source.bitmap.height = decoded.source_bitmap.height;
  cbz_state->current_source.bitmap.pixels.swap(decoded.source_bitmap.pixels);
  cbz_state->page_width = (float)std::max(1, decoded.original_width);
  cbz_state->page_height = (float)std::max(1, decoded.original_height);
  cbz_state->current_source.gpu = std::move(upload.texture);
  cbz_state->gpu_draw_failed = upload.attempted && !cbz_state->current_source.gpu.Valid();
  if (!upload.preview.empty()) {
    auto &preview = cbz_state->current_preview;
    preview.page = page_index;
    preview.zoom_index = -1;
    preview.bitmap_width = upload.preview_width;
    preview.bitmap_height = upload.preview_height;
    preview.pixels.swap(upload.preview);
  }
  return true;
}

bool EnsureCbzPreviewCache(Book::CbzState *cbz_state, int page_index,
                           Text *gpu_text = NULL) {
  if (!cbz_state)
    return false;
  PromoteCbzAdjacentSlotIfMatching(cbz_state, page_index);
  if (CbzPreviewCacheValid(cbz_state->current_preview, page_index))
    return true;
  cbz_state->preview_panel.valid = false;
  // Synchronous drawing needs both caches before presenting. Decode once at
  // the requested zoom so the preview and interactive view share the source.
  const int source_zoom = debug_runtime::ForceSynchronousCbzDecode()
                              ? cbz_state->viewport.zoom_index : 0;
  if (!EnsureCbzSourceLoaded(cbz_state, page_index, source_zoom, gpu_text))
    return false;

  if (CbzPreviewCacheValid(cbz_state->current_preview, page_index))
    return true;
  const pdf_view_utils::PreviewLayout preview_layout =
      pdf_view_utils::ComputePreviewLayout(
          cbz_state->page_width, cbz_state->page_height,
          cbz_state->target_bottom_width -
              2 * fixed_layout_preview::kPadding,
          cbz_state->target_bottom_height -
              2 * fixed_layout_preview::kPadding);
  fixed_perf::Timer perf_scale(&cbz_state->entries, page_index, cbz_state->viewport.zoom_index, "cbz.scale_preview");
  CbzBitmap scaled;
  if (!ScaleCbzBitmap(cbz_state->current_source.bitmap,
                      std::max(1, preview_layout.width),
                      std::max(1, preview_layout.height), true, &scaled)) {
    perf_scale.End(0);
    return false;
  }
  perf_scale.End(1, scaled.pixels.size()*sizeof(u16), scaled.width, scaled.height);

  cbz_state->current_preview.page = page_index;
  cbz_state->current_preview.zoom_index = -1;
  cbz_state->current_preview.bitmap_width = scaled.width;
  cbz_state->current_preview.bitmap_height = scaled.height;
  cbz_state->current_preview.pixels.swap(scaled.pixels);
  return true;
}

bool EnsureCbzInteractiveCache(Book::CbzState *cbz_state, int page_index,
                               Text *gpu_text = NULL) {
  if (!cbz_state)
    return false;
  PromoteCbzAdjacentSlotIfMatching(cbz_state, page_index);
  if (CbzBitmapCacheValid(cbz_state->current_interactive, page_index,
                          cbz_state->viewport.zoom_index)) {
    return true;
  }
  if (!EnsureCbzSourceLoaded(cbz_state, page_index, cbz_state->viewport.zoom_index, gpu_text))
    return false;

  // Draw the decoded source directly, including an accepted lower-resolution
  // memory fallback, instead of allocating and scaling a second bitmap.
  if (debug_runtime::ForceSynchronousCbzDecode() &&
      CbzSourceValid(cbz_state->current_source, page_index,
                     cbz_state->viewport.zoom_index,
                     cbz_state->target_top_width,
                     cbz_state->target_top_height))
    return true;

  const float fit_scale =
      std::min((float)cbz_state->target_top_width /
                   std::max(1.0f, cbz_state->page_width),
               (float)cbz_state->target_top_height /
                   std::max(1.0f, cbz_state->page_height));
  const float zoom = pdf_view_utils::ZoomForIndex(cbz_state->viewport.zoom_index);
  const int target_width = std::max(
      1, std::min(cbz_state->current_source.bitmap.width,
                  (int)(cbz_state->page_width * fit_scale * zoom + 0.5f)));
  const int target_height = std::max(
      1, std::min(cbz_state->current_source.bitmap.height,
                  (int)(cbz_state->page_height * fit_scale * zoom + 0.5f)));

  fixed_perf::Timer perf_scale(&cbz_state->entries, page_index, cbz_state->viewport.zoom_index, "cbz.scale_interactive");
  CbzBitmap scaled;
  // The interactive cache is for drag/page-turn responsiveness, not final
  // quality. Use the fast scaler here and keep HQ filtering only at blit time
  // when the viewer is idle.
  if (!ScaleCbzBitmap(cbz_state->current_source.bitmap, target_width,
                      target_height, false, &scaled)) {
    perf_scale.End(0);
    return false;
  }
  perf_scale.End(1, scaled.pixels.size()*sizeof(u16), scaled.width, scaled.height);

  cbz_state->current_interactive.page = page_index;
  cbz_state->current_interactive.zoom_index = cbz_state->viewport.zoom_index;
  cbz_state->current_interactive.bitmap_width = scaled.width;
  cbz_state->current_interactive.bitmap_height = scaled.height;
  cbz_state->current_interactive.pixels.swap(scaled.pixels);
  return true;
}

bool BlitCbzViewport(Text *ts, u16 *screen, int logical_height,
                     int draw_width, int draw_height,
                     const std::vector<u16> &pixels,
                     int bitmap_width, int bitmap_height,
                     const pdf_view_utils::NormalizedRect &viewport,
                     bool high_quality_filter) {
  if (!ts || !screen || bitmap_width <= 0 || bitmap_height <= 0 ||
      pixels.empty())
    return false;

  const int crop_x = std::max(
      0, std::min(bitmap_width - 1,
                  (int)(viewport.left * bitmap_width + 0.5f)));
  const int crop_y = std::max(
      0, std::min(bitmap_height - 1,
                  (int)(viewport.top * bitmap_height + 0.5f)));
  const int crop_w = std::max(
      1, std::min(bitmap_width - crop_x,
                  (int)(viewport.width * bitmap_width + 0.5f)));
  const int crop_h = std::max(
      1, std::min(bitmap_height - crop_y,
                  (int)(viewport.height * bitmap_height + 0.5f)));

  const pdf_view_utils::PreviewLayout layout =
      pdf_view_utils::ComputePreviewLayout((float)crop_w, (float)crop_h,
                                           draw_width, draw_height);

  fixed_layout_blit_utils::BlitRgb565BitmapScaledCrop(
      ts, screen, logical_height, layout.x, layout.y, layout.width,
      layout.height, pixels,
      bitmap_width, bitmap_height, crop_x, crop_y, crop_w, crop_h,
      high_quality_filter);
  return true;
}

bool BlitCbzCacheViewport(Text *ts, u16 *screen, int logical_height,
                          int draw_width, int draw_height,
                          const Book::CbzState::BitmapCache &cache,
                          const pdf_view_utils::NormalizedRect &viewport,
                          bool high_quality_filter) {
  return BlitCbzViewport(ts, screen, logical_height, draw_width, draw_height,
                         cache.pixels, cache.bitmap_width, cache.bitmap_height,
                         viewport, high_quality_filter);
}

void DrawCbzPreviewPanel(Book *book, Text *ts,
                         Book::CbzState *cbz_state,
                         int page_index,
                         const pdf_view_utils::PreviewLayout &preview_layout,
                         const pdf_view_utils::NormalizedRect &viewport) {
  if (!book || !ts || !cbz_state)
    return;

  const int viewport_x =
      preview_layout.x + (int)(viewport.left * preview_layout.width + 0.5f);
  const int viewport_y =
      preview_layout.y + (int)(viewport.top * preview_layout.height + 0.5f);
  const int viewport_w =
      std::max(1, (int)(viewport.width * preview_layout.width + 0.5f));
  const int viewport_h =
      std::max(1, (int)(viewport.height * preview_layout.height + 0.5f));
  const fixed_layout_preview_panel::Rect viewport_rect = {
      viewport_x, viewport_y, viewport_w, viewport_h};
  fixed_layout_preview_panel::Draw(
      book, ts, &cbz_state->preview_panel,
      cbz_state->current_preview.pixels.data(),
      cbz_state->current_preview.pixels.size(),
      cbz_state->current_preview.bitmap_width,
      cbz_state->current_preview.bitmap_height,
      page_index, cbz_state->viewport.zoom_index,
      ts->IsWideTopScreenActive(), preview_layout, viewport_rect);
}

bool HasCbzNeighborPending(const Book::CbzState *cbz_state, int page_index) {
  if (!cbz_state || cbz_state->page_count == 0)
    return false;
  const int next = page_index + 1;
  if (next < (int)cbz_state->page_count && cbz_state->failed_page != next &&
      !(cbz_state->next_slot.page == next &&
        CbzPreviewCacheValid(cbz_state->next_slot.preview, next) &&
        CbzBitmapCacheValid(cbz_state->next_slot.interactive, next,
                            cbz_state->viewport.zoom_index))) {
    return true;
  }
  const int prev = page_index - 1;
  if (prev >= 0 && cbz_state->failed_page != prev &&
      !(cbz_state->prev_slot.page == prev &&
        CbzPreviewCacheValid(cbz_state->prev_slot.preview, prev) &&
        CbzBitmapCacheValid(cbz_state->prev_slot.interactive, prev,
                            cbz_state->viewport.zoom_index))) {
    return true;
  }
  return false;
}

} // namespace

void Book::ResetCbzTransientViewState(bool restart_worker) {
  if (!IsCbz() || !cbz_state)
    return;

  cbz_state->preview_panel.valid = false;
  cbz_state->viewport.interaction_active = false;
  cbz_state->preload_pending = false;
  cbz_state->viewport.center_x = 0.5f;
  cbz_state->viewport.center_y = 0.5f;
  ResetCbzFailureState();
  ResetCbzPageBitmap(&cbz_state->current_source);
  ResetCbzBitmapCache(&cbz_state->current_preview);
  ResetCbzBitmapCache(&cbz_state->current_interactive);
  ResetCbzAdjacentSlot(&cbz_state->prev_slot);
  ResetCbzAdjacentSlot(&cbz_state->next_slot);

  if (!restart_worker)
    return;

  ShutdownCbzWorker(cbz_state);
  ResetCbzDecodeContext(&cbz_state->decode_context);
  // Reopen lazily after HOME/resume instead of reusing an old SD handle.
  cbz_state->archive_reader.Close();
  if (cbz_state->djvu)
    cbz_state->djvu->Suspend();
  InitCbzWorker(cbz_state);
}

void Book::DrawCurrentCbzView(Text *ts) {
  if (!ts || !IsCbz() || !cbz_state)
    return;

  if (cbz_state->page_count == 0)
    return;

  const bool wide = ts->IsWideTopScreenActive();
  if (cbz_state->wide_top_screen != wide) {
    cbz_state->gpu_draw_failed = false;
    cbz_state->wide_top_screen = wide;
  }

  const fixed_layout_screen::TargetDimensions top_dims =
      fixed_layout_screen::TargetDims((unsigned char)GetOrientation(), true);
  const fixed_layout_screen::TargetDimensions bottom_dims =
      fixed_layout_screen::TargetDims((unsigned char)GetOrientation(), false);
  if (cbz_state->target_top_width != top_dims.width ||
      cbz_state->target_top_height != top_dims.height ||
      cbz_state->target_bottom_width != bottom_dims.width ||
      cbz_state->target_bottom_height != bottom_dims.height) {
    fixed_layout_viewport_utils::ResetViewportForTargetChange(
        &cbz_state->viewport, pdf_view_utils::DefaultZoomIndex());
    ShutdownCbzWorker(cbz_state);
    ResetCbzPageBitmap(&cbz_state->current_source);
    ResetCbzBitmapCache(&cbz_state->current_preview);
    ResetCbzBitmapCache(&cbz_state->current_interactive);
    ResetCbzAdjacentSlot(&cbz_state->prev_slot);
    ResetCbzAdjacentSlot(&cbz_state->next_slot);
    cbz_state->gpu_draw_failed = false;
    cbz_state->target_top_width = top_dims.width;
    cbz_state->target_top_height = top_dims.height;
    cbz_state->target_bottom_width = bottom_dims.width;
    cbz_state->target_bottom_height = bottom_dims.height;
    InitCbzWorker(cbz_state);
  }

  const int page_index = ClampCbzPageIndex(GetPosition(), cbz_state->page_count);
  SetPosition(page_index);
  fixed_perf::BeginView(&cbz_state->entries, "CBZ", GetFileName(), page_index,
                       cbz_state->viewport.zoom_index,
                       cbz_state->target_top_width, cbz_state->target_top_height);

  if (cbz_state->current_preview.page != page_index)
    ResetCbzBitmapCache(&cbz_state->current_preview);
  if (cbz_state->current_interactive.page != page_index)
    ResetCbzBitmapCache(&cbz_state->current_interactive);

  if (!CbzPreviewCacheValid(cbz_state->current_preview, page_index))
    cbz_state->preview_panel.valid = false;
  if (!EnsureCbzPreviewCache(cbz_state, page_index, ts)) {
    cbz_state->preview_panel.valid = false;
    IStatusReporter *reporter = GetStatusReporter();
    if (reporter && cbz_state->failed_page == page_index &&
        cbz_state->logged_failed_page != page_index) {
      DBG_LOGF_CAT(reporter, DBG_LEVEL_WARN, DBG_CAT_RENDER,
                   "CBZ page load failed page=%d path=%s entry=%s reason=%s",
                   page_index, cbz_state->archive_path.c_str(),
                   cbz_state->entries[(size_t)page_index].normalized_path.c_str(),
                   cbz_state->last_error.c_str());
      cbz_state->logged_failed_page = page_index;
    }
    if (reporter) {
      DBG_LOGF(reporter, "CBZ load failed: showing fallback page=%d reason=%s",
               page_index, cbz_state->last_error.c_str());
    }
    DrawCbzLoadFailure(this, ts, page_index, cbz_state->last_error,
                       cbz_state->djvu != NULL);
    return;
  }

  // The synchronous source includes an accepted lower-resolution memory
  // fallback. Let the GPU scale it without a second full bitmap allocation.
  bool use_source = debug_runtime::ForceSynchronousCbzDecode() &&
      CbzSourceRenderable(cbz_state->current_source, page_index,
                     cbz_state->viewport.zoom_index,
                     cbz_state->target_top_width,
                     cbz_state->target_top_height);
  if (debug_runtime::ForceSynchronousCbzDecode() && !use_source &&
      !CbzBitmapCacheValid(cbz_state->current_interactive, page_index,
                           cbz_state->viewport.zoom_index)) {
    EnsureCbzInteractiveCache(cbz_state, page_index, ts);
    use_source = CbzSourceRenderable(cbz_state->current_source, page_index,
                                cbz_state->viewport.zoom_index,
                                cbz_state->target_top_width,
                                cbz_state->target_top_height);
  }

  const pdf_view_utils::NormalizedRect viewport =
      ComputeCurrentCbzViewport(cbz_state);
  cbz_state->viewport.center_x = viewport.left + viewport.width * 0.5f;
  cbz_state->viewport.center_y = viewport.top + viewport.height * 0.5f;
  const bool has_interactive = CbzBitmapCacheValid(
      cbz_state->current_interactive, page_index, cbz_state->viewport.zoom_index);
  const bool high_quality_viewport = !cbz_state->viewport.interaction_active;
  const pdf_view_utils::PreviewLayout preview_layout =
      pdf_view_utils::ComputePreviewLayoutInBounds(
          cbz_state->page_width, cbz_state->page_height,
          fixed_layout_preview::kPadding, fixed_layout_preview::kPadding,
          cbz_state->target_bottom_width -
              2 * fixed_layout_preview::kPadding,
          cbz_state->target_bottom_height -
              2 * fixed_layout_preview::kPadding);

  ScopedTextRenderState saved_state(ts);
  ts->SetStyle(TEXT_STYLE_BROWSER);
  ts->margin.bottom = 0;

  bool gpu_drawn = false;
  if (use_source && !cbz_state->gpu_draw_failed) {
    Book::CbzState::PageBitmap &source = cbz_state->current_source;
    if (source.gpu.Upload(ts, source.bitmap.pixels.data(),
                          source.bitmap.pixels.size(), source.bitmap.width,
                          source.bitmap.height, source.bitmap.width,
                          source.generation)) {
      const auto layout = pdf_view_utils::ComputePreviewLayout(
          std::max(1, (int)(viewport.width * source.bitmap.width + 0.5f)),
          std::max(1, (int)(viewport.height * source.bitmap.height + 0.5f)),
          cbz_state->target_top_width, cbz_state->target_top_height);
      gpu_drawn = fixed_layout_gpu::Queue(
          ts, source.gpu, {0, 0, 1, 1},
          {viewport.left, viewport.top, viewport.width, viewport.height},
          {(float)layout.x, (float)layout.y, (float)layout.width,
           (float)layout.height});
      if (gpu_drawn)
        std::vector<u16>().swap(source.bitmap.pixels);
      else {
        source.gpu.Reset();
        if (source.bitmap.pixels.empty())
          use_source = EnsureCbzSourceLoaded(cbz_state, page_index,
                                             cbz_state->viewport.zoom_index);
        // Reconstruction above starts a new source; keep this failed request
        // on CPU until navigation or a real source/configuration change.
        cbz_state->gpu_draw_failed = true;
      }
    }
  }
  if (!gpu_drawn) {
    ts->SetScreen(ts->screenleft);
    ts->ClearScreen();
    if (use_source) {
      const CbzBitmap &source = cbz_state->current_source.bitmap;
      BlitCbzViewport(ts, ts->screenleft, cbz_state->target_top_height,
                      cbz_state->target_top_width, cbz_state->target_top_height,
                      source.pixels, source.width, source.height, viewport,
                      high_quality_viewport);
    } else if (has_interactive) {
      BlitCbzCacheViewport(
          ts, ts->screenleft, cbz_state->target_top_height,
          cbz_state->target_top_width, cbz_state->target_top_height,
          cbz_state->current_interactive, viewport, high_quality_viewport);
    } else {
      BlitCbzCacheViewport(
          ts, ts->screenleft, cbz_state->target_top_height,
          cbz_state->target_top_width, cbz_state->target_top_height,
          cbz_state->current_preview, viewport, high_quality_viewport);
    }
  }
  DrawCbzPreviewPanel(this, ts, cbz_state, page_index, preview_layout,
                      viewport);
  fixed_perf::Drawn(use_source || has_interactive ? 2 : 1);
}

void Book::SetCbzViewportInteraction(bool active) {
  if (!IsCbz() || !cbz_state)
    return;
  cbz_state->viewport.interaction_active = active;
}

void Book::ResetCbzViewport() {
  if (!IsCbz() || !cbz_state)
    return;
  const fixed_layout_viewport_utils::PageTurnDirection direction =
      (GetPrefs() && GetPrefs()->fixed_layout_rtl)
          ? fixed_layout_viewport_utils::PAGE_TURN_RIGHT_TO_LEFT
          : fixed_layout_viewport_utils::PAGE_TURN_LEFT_TO_RIGHT;
  const fixed_layout_viewport_utils::ViewportCenter center =
      fixed_layout_viewport_utils::DefaultPageTurnViewportCenter(direction);
  cbz_state->viewport.center_x = center.x;
  cbz_state->viewport.center_y = center.y;
  cbz_state->viewport.interaction_active = false;
}

bool Book::ChangeCbzZoom(int delta) {
  if (!IsCbz() || !cbz_state || delta == 0)
    return false;

  const int next = std::min(
      cbz_state->viewport.max_zoom_index,
      pdf_view_utils::ClampInteractiveZoomIndexForDevice(
          cbz_state->viewport.zoom_index + delta, cbz_state->is_new_3ds));
  if (next == cbz_state->viewport.zoom_index)
    return false;

  cbz_state->viewport.zoom_index = next;
  ResetCbzBitmapCache(&cbz_state->current_interactive);
  ResetCbzAdjacentSlot(&cbz_state->prev_slot);
  ResetCbzAdjacentSlot(&cbz_state->next_slot);
  cbz_state->preload_pending = false;
  return true;
}

bool Book::MoveCbzViewportToPreview(int touch_x, int touch_y) {
  if (!IsCbz() || !cbz_state)
    return false;

  const pdf_view_utils::PreviewLayout preview =
      pdf_view_utils::ComputePreviewLayoutInBounds(
          cbz_state->page_width, cbz_state->page_height,
          fixed_layout_preview::kPadding, fixed_layout_preview::kPadding,
          cbz_state->target_bottom_width -
              2 * fixed_layout_preview::kPadding,
          cbz_state->target_bottom_height -
              2 * fixed_layout_preview::kPadding);
  const pdf_view_utils::NormalizedRect viewport =
      ComputeCurrentCbzViewport(cbz_state);
  const pdf_view_utils::NormalizedPoint center =
      pdf_view_utils::RecenterViewportFromPreview(preview, viewport, touch_x,
                                                  touch_y);
  const float dx = std::abs(center.x - cbz_state->viewport.center_x);
  const float dy = std::abs(center.y - cbz_state->viewport.center_y);
  if (dx < 0.0005f && dy < 0.0005f)
    return false;

  cbz_state->viewport.center_x = center.x;
  cbz_state->viewport.center_y = center.y;
  return true;
}

bool Book::TranslateCbzViewport(float dx, float dy) {
  if (!IsCbz() || !cbz_state)
    return false;
  const float new_x =
      std::max(0.0f, std::min(1.0f, cbz_state->viewport.center_x + dx));
  const float new_y =
      std::max(0.0f, std::min(1.0f, cbz_state->viewport.center_y + dy));
  if (std::abs(new_x - cbz_state->viewport.center_x) < 0.0005f &&
      std::abs(new_y - cbz_state->viewport.center_y) < 0.0005f)
    return false;
  cbz_state->viewport.center_x = new_x;
  cbz_state->viewport.center_y = new_y;
  return true;
}

bool Book::JumpCbzChapter(int delta) {
  if (!IsCbz())
    return false;
  const int page = fixed_layout_viewport_utils::FindChapterPage(
      chapters, GetPosition(), delta);
  if (page < 0)
    return false;
  SetPosition(page);
  return true;
}

bool Book::HasPendingCbzDeferredWork() const {
  if (!IsCbz() || !cbz_state || cbz_state->page_count == 0)
    return false;
  if (debug_runtime::ForceSynchronousCbzDecode())
    return false;

  const int page_index = ClampCbzPageIndex(position, cbz_state->page_count);
  if (cbz_state->failed_page == page_index)
    return false;
  if (!CbzPreviewCacheValid(cbz_state->current_preview, page_index))
    return true;
  if (!CbzBitmapCacheValid(cbz_state->current_interactive, page_index,
                           cbz_state->viewport.zoom_index)) {
    return true;
  }
  switch (GetCbzWorkerQueueState(cbz_state)) {
    case CBZ_WORKER_READY_TO_INTEGRATE:
      return true;
    case CBZ_WORKER_PENDING:
      return false;
    case CBZ_WORKER_IDLE:
      break;
  }
  return HasCbzNeighborPending(cbz_state, page_index);
}

u32 Book::GetCbzDeferredDelayMs() const {
  if (!IsCbz() || !cbz_state || cbz_state->page_count == 0)
    return 0;
  if (debug_runtime::ForceSynchronousCbzDecode())
    return 0;

  const int page_index = ClampCbzPageIndex(position, cbz_state->page_count);
  if (!CbzPreviewCacheValid(cbz_state->current_preview, page_index) ||
      !CbzBitmapCacheValid(cbz_state->current_interactive, page_index,
                           cbz_state->viewport.zoom_index)) {
    return kCbzInteractiveDeferredDelayMs;
  }
  switch (GetCbzWorkerQueueState(cbz_state)) {
    case CBZ_WORKER_READY_TO_INTEGRATE:
    case CBZ_WORKER_PENDING:
      return 0;
    case CBZ_WORKER_IDLE:
      break;
  }
  return HasCbzNeighborPending(cbz_state, page_index)
             ? kCbzPreloadDeferredDelayMs
             : 0;
}

bool Book::PumpDeferredCbzWork(u32 budget_ms) {
  (void)budget_ms;
  if (!IsCbz() || !cbz_state || cbz_state->page_count == 0)
    return false;
  if (debug_runtime::ForceSynchronousCbzDecode())
    return false;

  const int page_index = ClampCbzPageIndex(position, cbz_state->page_count);
  const u64 start_ms = osGetTime();
  bool worked = false;

  if (!CbzPreviewCacheValid(cbz_state->current_preview, page_index)) {
    const bool preview_worked = EnsureCbzPreviewCache(cbz_state, page_index);
    worked = preview_worked || worked;
    if (budget_ms > 0 && osGetTime() - start_ms >= budget_ms)
      return worked;
  }

  if (!CbzBitmapCacheValid(cbz_state->current_interactive, page_index,
                           cbz_state->viewport.zoom_index)) {
    if (EnsureCbzInteractiveCache(cbz_state, page_index))
      worked = true;
    if (budget_ms > 0 && osGetTime() - start_ms >= budget_ms)
      return worked;
  }

  const CbzPreloadPumpResult preload_result =
      PumpCbzPreloadWorker(cbz_state, page_index);
  return worked || preload_result == CbzPreloadPumpResult::Integrated;
}

void Book::CancelCbzDeferredWork() {
  if (!IsCbz() || !cbz_state)
    return;
  cbz_state->preload_pending = false;
}
