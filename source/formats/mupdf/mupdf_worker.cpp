#include "formats/common/fixed_layout_gpu_upload.h"
#include "shared/fixed_layout_perf.h"
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "formats/mupdf/mupdf_worker.h"

#include "shared/debug_log.h"
#include "formats/common/fixed_layout_blit_utils.h"
#include "formats/mupdf/mupdf_render_policy_utils.h"
#include "formats/mupdf/mupdf_view.h"
#include "formats/common/fixed_layout_mosaic_config.h"
#include "formats/common/fixed_layout_mosaic_utils.h"
#include <cmath>
#ifdef __3DS__
#include <malloc.h>
#endif


namespace {

inline void ReleaseBitmapCacheMemory(Book::MuPdfState::BitmapCache *cache) {
  if (!cache)
    return;
  ResetBitmapCache(cache);
  std::vector<u16>().swap(cache->pixels); // force capacity to 0
}

} // namespace

void ResetMuPdfRenderFailureState(Book::MuPdfState *mupdf_state) {
  if (!mupdf_state)
    return;
  mupdf_state->gpu_draw_failed = false;
  mupdf_state->interactive_render_failed_page = -1;
  mupdf_state->interactive_render_failed_zoom = -1;
}

bool HasMuPdfInteractiveRenderFailed(const Book::MuPdfState *mupdf_state,
                                     int page_index) {
  return mupdf_state &&
         mupdf_state->interactive_render_failed_page == page_index &&
         mupdf_state->interactive_render_failed_zoom ==
             mupdf_state->viewport.zoom_index;
}

void ReleaseMuPdfMemoryForSuspendImpl(Book::MuPdfState *mupdf_state) {
  if (!mupdf_state)
    return;
  mupdf_state->preview_panel.valid = false;
  ReleaseBitmapCacheMemory(&mupdf_state->current_preview);
  ReleaseBitmapCacheMemory(&mupdf_state->current_interactive_tile);
  ResetMuPdfRenderFailureState(mupdf_state);
  if (mupdf_state->cached_display_list && mupdf_state->ctx) {
    fz_drop_display_list(mupdf_state->ctx, mupdf_state->cached_display_list);
    mupdf_state->cached_display_list = NULL;
  }
  mupdf_state->cached_display_list_page = -1;
  mupdf_state->cached_display_list_bytes = 0;
  mupdf_state->mosaic.Clear();
  mupdf_state->preview_pending = false;
  if (mupdf_state->kept_display_list && mupdf_state->ctx)
    fz_drop_display_list(mupdf_state->ctx, mupdf_state->kept_display_list);
  mupdf_state->kept_display_list = NULL;
  mupdf_state->kept_display_list_page = -1;
  mupdf_state->kept_display_list_bytes = 0;
}

// Called before the cached list of another page is replaced. Keeps it as the
// "previous page" list when the heap has headroom for it plus the next list,
// otherwise drops it (Old3DS heap is tight; the kept list is the first thing
// given back on any allocation failure or suspend).
static void RetireMuPdfDisplayList(Book::MuPdfState *s) {
  if (!s->ctx)
    return;
  if (s->kept_display_list) {
    fz_drop_display_list(s->ctx, s->kept_display_list);
    s->kept_display_list = NULL;
    s->kept_display_list_page = -1;
    s->kept_display_list_bytes = 0;
  }
  if (!s->cached_display_list)
    return;
  bool keep = false;
  if (fixed_layout_mosaic::kKeepPreviousList) {
#ifdef __3DS__
    const struct mallinfo mi = mallinfo();
    keep = fixed_layout_mosaic::ShouldKeepDisplayList(
        (size_t)mi.fordblks, s->cached_display_list_bytes, s->is_new_3ds);
#endif
  }
  if (keep) {
    s->kept_display_list = s->cached_display_list;
    s->kept_display_list_page = s->cached_display_list_page;
    s->kept_display_list_bytes = s->cached_display_list_bytes;
  } else {
    fz_drop_display_list(s->ctx, s->cached_display_list);
  }
  s->cached_display_list = NULL;
  s->cached_display_list_page = -1;
  s->cached_display_list_bytes = 0;
}

bool EnsureMuPdfDisplayListForPage(Book::MuPdfState *mupdf_state,
                                        int page_index,
                                        fz_display_list **out_list) {
  if (!mupdf_state || !out_list)
    return false;
  if (mupdf_state->cached_display_list_page == page_index &&
      mupdf_state->cached_display_list) {
    *out_list = mupdf_state->cached_display_list;
    return true;
  }

  if (fixed_layout_mosaic::kKeepPreviousList &&
      mupdf_state->kept_display_list_page == page_index &&
      mupdf_state->kept_display_list && mupdf_state->ctx) {
    // Going back to the page visited before this one: its list is still here,
    // so skip pdf.display_list. The list being left becomes the kept one when
    // the heap can afford both.
    const uint64_t started = fixed_perf::Now();
    fz_display_list *wanted = mupdf_state->kept_display_list;
    const size_t wanted_bytes = mupdf_state->kept_display_list_bytes;
    mupdf_state->kept_display_list = NULL;
    mupdf_state->kept_display_list_page = -1;
    mupdf_state->kept_display_list_bytes = 0;
    RetireMuPdfDisplayList(mupdf_state);
    mupdf_state->cached_display_list = wanted;
    mupdf_state->cached_display_list_page = page_index;
    mupdf_state->cached_display_list_bytes = wanted_bytes;
    fixed_perf::Record(mupdf_state->doc, page_index, -1, "pdf.display_list_kept",
                       fixed_perf::Now() - started, 1, wanted_bytes);
    *out_list = wanted;
    return true;
  }
  RetireMuPdfDisplayList(mupdf_state);
  *out_list = NULL;
  return true;
}

bool IsMuPdfPageRenderBlocked(Book::MuPdfState *mupdf_state, int page_index) {
  if (!mupdf_state)
    return false;
  if (mupdf_state->document_kind == app_flow_utils::MuPdfDocumentKind::Pdf) {
    u8 *status = page_index >= 0 &&
        (size_t)page_index < mupdf_state->page_complexity_status.size()
        ? &mupdf_state->page_complexity_status[(size_t)page_index] : NULL;
    bool skip = status && *status == 2;
    if (!status || *status == 0) {
      int xobject_count = 0;
      size_t content_bytes = 0;
      if (EstimateMuPdfPageRenderComplexity(
              mupdf_state->ctx, mupdf_state->doc, page_index,
              &xobject_count, &content_bytes)) {
        skip = mupdf_render_policy_utils::ShouldSkipPdfPageRender(
            mupdf_state->document_kind, xobject_count, content_bytes);
        if (status)
          *status = skip ? 2 : 1;
        if (skip)
          DBG_LOGF_CAT(mupdf_state->reporter, DBG_LEVEL_WARN, DBG_CAT_RENDER,
                       "MUPDF preview: skip-complex page=%d xobjects=%d "
                       "content_bytes=%u",
                       page_index, xobject_count, (unsigned)content_bytes);
      }
    }
    if (skip) {
      mupdf_state->page_too_complex_for_device = page_index;
      return true;
    }
  }
  return false;
}

bool EnsureCurrentMuPdfPreviewCache(Book::MuPdfState *mupdf_state, int page_index,
                                    Text *gpu_text) {
  if (!mupdf_state)
    return false;
  DBG_LOGF_CAT(mupdf_state->reporter, DBG_LEVEL_TRACE, DBG_CAT_RENDER,
               "MUPDF preview: enter page=%d cached=%d current_page=%d",
               page_index,
               BitmapCacheValid(mupdf_state->current_preview, page_index) ? 1
                                                                          : 0,
               mupdf_state->current_preview.page);
  if (BitmapCacheValid(mupdf_state->current_preview, page_index))
    return true;
  mupdf_state->preview_panel.valid = false;

  RenderedMuPdfBitmap rendered;
  float page_width = mupdf_state->page_width;
  float page_height = mupdf_state->page_height;
  const float preview_scale = ComputeMuPdfPreviewScale(page_width, page_height, mupdf_state->target_bottom_width, mupdf_state->target_bottom_height);
  DBG_LOGF_CAT(
      mupdf_state->reporter, DBG_LEVEL_TRACE, DBG_CAT_RENDER,
      "MUPDF preview: render-begin page=%d scale=%.4f page_size=(%.2f,%.2f)",
      page_index, (double)preview_scale, (double)page_width,
      (double)page_height);
  if (IsMuPdfPageRenderBlocked(mupdf_state, page_index))
    return false;
  // Reuse a complete bounded top raster at any zoom. A cropped high-zoom tile
  // still needs the independent overview render below.
  if (EnsureCurrentMuPdfInteractiveTile(mupdf_state, page_index, gpu_text)) {
    if (BitmapCacheValid(mupdf_state->current_preview, page_index))
      return true;
    const Book::MuPdfState::BitmapCache &tile =
        mupdf_state->current_interactive_tile;
    if (tile.PixelCount() > 0 && tile.PixelData() && tile.left == 0.0f &&
        tile.top == 0.0f && tile.width == 1.0f && tile.height == 1.0f) {
      // Use page geometry: a native-wide bitmap has twice the samples along
      // one axis, but the preview must keep the document's aspect ratio.
      const pdf_view_utils::PreviewLayout layout =
          pdf_view_utils::ComputePreviewLayout(
              mupdf_state->page_width, mupdf_state->page_height,
              mupdf_state->target_bottom_width - 2 * kPdfPreviewPadding,
              mupdf_state->target_bottom_height - 2 * kPdfPreviewPadding);
      rendered.width = std::max(1, layout.width);
      rendered.height = std::max(1, layout.height);
      rendered.pixels.resize((size_t)rendered.width * rendered.height);
      fixed_layout_blit_utils::BlitRgb565SurfaceScaledCrop(
          rendered.pixels.data(), rendered.width, rendered.width, rendered.height,
          0, 0, rendered.width, rendered.height, tile.PixelData(), tile.PixelCount(),
          tile.bitmap_width, tile.bitmap_height, 0, 0,
          tile.bitmap_width, tile.bitmap_height, true);
      StoreBitmapCache(&mupdf_state->current_preview, page_index, -1,
                       0.0f, 0.0f, 1.0f, 1.0f, &rendered);
      return true;
    }
  }
  // Keep one interpretation of the current page for preview and zoom.
  fz_display_list *display_list = NULL;
  if (!EnsureMuPdfDisplayListForPage(mupdf_state, page_index, &display_list))
    return false;
  fz_display_list *new_list = NULL;
  if (!RenderMuPdfBitmap(mupdf_state->ctx, mupdf_state->doc, page_index,
                         preview_scale, &rendered, &page_width, &page_height,
                         NULL, display_list, display_list ? NULL : &new_list,
                         mupdf_state->reporter, "pdf.preview_total")) {
    DBG_LOGF_CAT(mupdf_state->reporter, DBG_LEVEL_WARN, DBG_CAT_RENDER,
                 "MUPDF preview: render-failed page=%d", page_index);
    return false;
  }
  if (new_list) {
    mupdf_state->cached_display_list = new_list;
    mupdf_state->cached_display_list_page = page_index;
    mupdf_state->cached_display_list_bytes = LastMuPdfDisplayListBytes();
  }
  DBG_LOGF_CAT(mupdf_state->reporter, DBG_LEVEL_TRACE, DBG_CAT_RENDER,
               "MUPDF preview: render-done page=%d bmp=%dx%d", page_index,
               rendered.width, rendered.height);

  // The preview raster covers the complete page, including white margins.
  // Navigation uses full-page bounds; ink bounds would mislabel this bitmap
  // as a crop when it is used as the main view's fallback.
  StoreBitmapCache(&mupdf_state->current_preview, page_index, -1, 0.0f, 0.0f,
                   1.0f, 1.0f, &rendered);
  mupdf_state->page_width = page_width;
  mupdf_state->page_height = page_height;
  DBG_LOGF_CAT(
      mupdf_state->reporter, DBG_LEVEL_TRACE, DBG_CAT_RENDER,
      "MUPDF preview: cache-store-done page=%d content=(%.3f,%.3f %.3f x %.3f)",
      page_index, 0.0, 0.0, 1.0, 1.0);
  return true;
}

bool EnsureCurrentMuPdfInteractiveTile(Book::MuPdfState *mupdf_state,
                                         int page_index, Text *gpu_text) {
  if (!mupdf_state)
    return false;
  // Mosaic zoom: fixed GPU tiles replace this raster. They are produced by the
  // draw owner (DrawMuPdfMosaic); nothing to prepare here.
  if (UseMuPdfMosaic(mupdf_state))
    return true;
  const pdf_view_utils::NormalizedRect viewport =
      ComputeCurrentMuPdfViewport(mupdf_state);
  Book::MuPdfState::BitmapCache &cache = mupdf_state->current_interactive_tile;
  // After a zoom change the previous tile may still span the viewport. Keep
  // presenting it (scaled) until the idle pump releases the sharp render.
  const bool defer_refine = mupdf_state->refine_pending &&
      !mupdf_state->refine_go &&
      MuPdfInteractiveTileCoversViewport(mupdf_state, page_index, viewport);
  if (!defer_refine) {
    mupdf_state->refine_pending = false;
    mupdf_state->refine_go = false;
  } else {
    return true;
  }
  if (CanReuseMuPdfInteractiveRaster(mupdf_state,page_index,viewport))
    return true;
  if (cache.page != page_index ||
      cache.zoom_index != mupdf_state->viewport.zoom_index ||
      cache.left > viewport.left + 0.000001f ||
      cache.top > viewport.top + 0.000001f ||
      cache.left + cache.width < viewport.left + viewport.width - 0.000001f ||
      cache.top + cache.height < viewport.top + viewport.height - 0.000001f) {
    // Replace only when the visible region leaves the cached raster. Drop it before
    // allocating its replacement, including a failure recorded for that tile.
    ResetBitmapCache(&cache);
    ResetMuPdfRenderFailureState(mupdf_state);
    // Keep the request key even on failure. The draw owner otherwise resets
    // unmatched keys, which would erase the failed viewport and retry forever.
    cache.page = page_index;
    cache.zoom_index = mupdf_state->viewport.zoom_index;
    cache.left = viewport.left;
    cache.top = viewport.top;
    cache.width = viewport.width;
    cache.height = viewport.height;
  }
  if (BitmapCacheValid(cache, page_index) &&
      cache.zoom_index == mupdf_state->viewport.zoom_index)
    return true;
  if (HasMuPdfInteractiveRenderFailed(mupdf_state, page_index))
    return false;

  fz_display_list *display_list = NULL;
  if (!EnsureMuPdfDisplayListForPage(mupdf_state, page_index, &display_list))
    return false;

  RenderedMuPdfBitmap rendered;
  fz_display_list *new_list = NULL;
  float page_width = mupdf_state->page_width;
  float page_height = mupdf_state->page_height;
  // A visible tile uses the display resolution even when the page
  // aspect differs from the screen. Rendering the whole page at fit scale
  // undersamples the subsequent cover crop and wastes memory at high zoom.
  const float render_scale = ComputeFitScale(
      page_width * viewport.width, page_height * viewport.height,
      mupdf_state->target_top_width, mupdf_state->target_top_height);
  const float density_x = mupdf_state->wide_top_screen && mupdf_state->target_top_width == 400 ? 2.0f : 1.0f;
  const float density_y = mupdf_state->wide_top_screen && mupdf_state->target_top_height == 400 ? 2.0f : 1.0f;
  // Keep one current-page raster. New3DS can retain up
  // to 8 MiB of RGB565 pixels; Old3DS keeps its existing 2 MiB ceiling.
  const size_t raster_pixel_limit = mupdf_state->is_new_3ds
      ? 4u * 1024u * 1024u : 1024u * 1024u;
  pdf_view_utils::NormalizedRect region = viewport;
  // Prepare all of the current page at the requested resolution when it fits.
  // New3DS does this before a high-zoom gesture, avoiding tile crossings.
  // Count native-wide samples in the same bounded memory budget.
  const double full_pixels = std::ceil(page_width * render_scale + 1.0f) *
      std::ceil(page_height * render_scale + 1.0f) * density_x * density_y;
  if (full_pixels <= (double)raster_pixel_limit &&
      (mupdf_state->is_new_3ds || mupdf_state->viewport.interaction_active ||
       pdf_view_utils::ZoomForIndex(mupdf_state->viewport.zoom_index) <= 2.0f)) {
    region = pdf_view_utils::NormalizedRect{0, 0, 1, 1};
  } else {
    // Page does not fit: grow the tile toward the pixel budget so panning
    // crosses its border less often. Old3DS keeps the tile near the sizes
    // already seen to fit its heap, with a smaller minimum margin: a wide
    // viewport at 1.5x per axis alone reached ~450k samples (1.3 MiB RGB
    // pixmap, ~62 ms upload) and left only ~100 KB of heap on a 2DS XL.
    const bool new3ds = mupdf_state->is_new_3ds;
    const double budget = new3ds
        ? 0.9 * (double)raster_pixel_limit
        : std::min(0.9 * (double)raster_pixel_limit, 380000.0);
    region = pdf_view_utils::GrowViewportTileRegion(viewport, full_pixels,
                                                     budget,
                                                     new3ds ? 1.5 : 1.3);
  }
  const bool expanded = region.left != viewport.left || region.top != viewport.top ||
             region.width != viewport.width || region.height != viewport.height;
  const pdf_view_utils::NormalizedRect *crop = &region;
  const bool make_preview = region.left == 0 && region.top == 0 &&
      region.width == 1 && region.height == 1 &&
      !BitmapCacheValid(mupdf_state->current_preview, page_index);
  fixed_layout_gpu::DecodedUpload upload(gpu_text, cache.generation + 1,
      make_preview ? mupdf_state->target_bottom_width - 2 * kPdfPreviewPadding : 0,
      make_preview ? mupdf_state->target_bottom_height - 2 * kPdfPreviewPadding : 0);
  const auto sink = upload.Sink();
  const auto *gpu_sink = gpu_text && !mupdf_state->gpu_draw_failed
      ? &sink : nullptr;
  bool render_ok = RenderMuPdfBitmap(mupdf_state->ctx, mupdf_state->doc, page_index,
                       render_scale, &rendered, &page_width, &page_height, crop,
                       display_list, display_list ? NULL : &new_list,
                       mupdf_state->reporter, NULL,
                       density_x, density_y, expanded, raster_pixel_limit, gpu_sink);
  if (!render_ok && expanded) {
    // The border is optional. Retry just the visible area before reducing density.
    region = viewport;
    upload.preview_box_width = upload.preview_box_height = 0;
    render_ok = RenderMuPdfBitmap(mupdf_state->ctx, mupdf_state->doc, page_index,
        render_scale, &rendered, &page_width, &page_height, &region, display_list,
        display_list ? NULL : &new_list, mupdf_state->reporter, NULL,
        density_x, density_y, false, raster_pixel_limit, gpu_sink);
  }
  if (!render_ok && mupdf_state->wide_top_screen) {
    // Allocation failure at native density must still leave the book readable.
    render_ok = RenderMuPdfBitmap(mupdf_state->ctx, mupdf_state->doc, page_index,
        render_scale, &rendered, &page_width, &page_height, crop, display_list,
        display_list ? NULL : &new_list, mupdf_state->reporter, NULL,
        1, 1, false, raster_pixel_limit, gpu_sink);
  }
  if (!render_ok) {
    mupdf_state->interactive_render_failed_page = page_index;
    mupdf_state->interactive_render_failed_zoom =
        mupdf_state->viewport.zoom_index;
    DBG_LOGF_CAT(mupdf_state->reporter, DBG_LEVEL_WARN, DBG_CAT_RENDER,
                 "MUPDF interactive: render-disabled page=%d zoom=%d",
                 page_index, mupdf_state->viewport.zoom_index);
    return false;
  }

  StoreBitmapCache(&mupdf_state->current_interactive_tile, page_index,
                   mupdf_state->viewport.zoom_index, region.left, region.top,
                   region.width, region.height, &rendered);
  if (upload.texture.Valid())
    cache.gpu = std::move(upload.texture);
  else if (upload.attempted)
    mupdf_state->gpu_draw_failed = true;
  if (!upload.preview.empty()) {
    RenderedMuPdfBitmap preview;
    preview.width = upload.preview_width;
    preview.height = upload.preview_height;
    preview.pixels.swap(upload.preview);
    StoreBitmapCache(&mupdf_state->current_preview, page_index, -1,
                     0, 0, 1, 1, &preview);
  }
  mupdf_state->page_width = page_width;
  mupdf_state->page_height = page_height;
  if (new_list && !display_list) {
    mupdf_state->cached_display_list = new_list;
    mupdf_state->cached_display_list_page = page_index;
    mupdf_state->cached_display_list_bytes = LastMuPdfDisplayListBytes();
  }
  return true;
}
