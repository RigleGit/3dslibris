// SPDX-License-Identifier: AGPL-3.0-or-later
// Viewport state management (pan, zoom, chapter navigation) for MuPDF views.
// Render pipeline and blit helpers are in mupdf_render.cpp.

#include "formats/mupdf/mupdf_view.h"

#include "book/page.h"
#include "formats/common/fixed_layout_viewport_utils.h"
#include "settings/prefs.h"
#include "shared/debug_log.h"
#include "ui/text.h"

bool MuPdfInteractiveTileCoversViewport(
    const Book::MuPdfState *state, int page_index,
    const pdf_view_utils::NormalizedRect &viewport) {
  if (!state)
    return false;
  const Book::MuPdfState::BitmapCache &cache = state->current_interactive_tile;
  const float epsilon = 0.000001f;
  return BitmapCacheValid(cache, page_index) && cache.width > 0 &&
         cache.height > 0 && viewport.width > 0 && viewport.height > 0 &&
         cache.left <= viewport.left + epsilon &&
         cache.top <= viewport.top + epsilon &&
         cache.left + cache.width >= viewport.left + viewport.width - epsilon &&
         cache.top + cache.height >= viewport.top + viewport.height - epsilon;
}

bool CanReuseMuPdfInteractiveRaster(
    const Book::MuPdfState *state, int page_index,
    const pdf_view_utils::NormalizedRect &viewport) {
  if (!MuPdfInteractiveTileCoversViewport(state, page_index, viewport))
    return false;
  const Book::MuPdfState::BitmapCache &cache = state->current_interactive_tile;
  // Preserve a successful lower-density fallback at its original zoom. Retry
  // only after the request changes, rather than rerasterizing every frame.
  if (cache.zoom_index == state->viewport.zoom_index)
    return true;
  const auto layout = pdf_view_utils::ComputePreviewLayout(
      state->page_width * viewport.width, state->page_height * viewport.height,
      state->target_top_width, state->target_top_height);
  if (layout.width <= 0 || layout.height <= 0)
    return false;
  const int dx =
      state->wide_top_screen && state->target_top_width == 400 ? 2 : 1;
  const int dy =
      state->wide_top_screen && state->target_top_height == 400 ? 2 : 1;
  return cache.bitmap_width * viewport.width / cache.width + 0.001f >=
             layout.width * dx &&
         cache.bitmap_height * viewport.height / cache.height + 0.001f >=
             layout.height * dy;
}

namespace {

static void UpdateMuPdfCachesForZoom(Book::MuPdfState *mupdf_state) {
  if (!mupdf_state)
    return;
  const auto viewport = ComputeCurrentMuPdfViewport(mupdf_state);
  const int tile_page = mupdf_state->current_interactive_tile.page;
  mupdf_state->draw.ZoomChanged(false);
  if (UseMuPdfMosaic(mupdf_state)) {
    // Fixed GPU tiles take over. A classic tile that still spans the viewport
    // and the tiles of the previous zoom stay as scaled stand-ins until the
    // idle pump releases the sharp ones (as in the single-tile
    // progressive path).
    const bool tile_covers =
        MuPdfInteractiveTileCoversViewport(mupdf_state, tile_page, viewport);
    if (!tile_covers)
      ResetBitmapCache(&mupdf_state->current_interactive_tile);
    mupdf_state->draw.ZoomChanged(tile_covers ||
                                  mupdf_state->mosaic.HasTiles());
  } else {
    // Back to the classic raster: stand-in mosaic tiles would never be drawn.
    mupdf_state->mosaic.Clear();
    if (CanReuseMuPdfInteractiveRaster(mupdf_state, tile_page, viewport)) {
      // Already sharp enough for the new zoom.
    } else if (MuPdfInteractiveTileCoversViewport(mupdf_state, tile_page,
                                                  viewport)) {
      // Present the cached tile scaled by the GPU right away, like CBZ, and
      // let the idle pump re-rasterize the sharp tile afterwards.
      mupdf_state->draw.ZoomChanged(true);
    } else {
      ResetBitmapCache(&mupdf_state->current_interactive_tile);
    }
  }
  // Zoom changes raster dimensions, not the page's drawing commands.
  // Keep the list; EnsureMuPdfDisplayListForPage invalidates it on page change.
  ResetMuPdfRenderFailureState(mupdf_state);
}

} // namespace

MuPdfNavigationBounds GetMuPdfNavigationBounds(float content_left,
                                               float content_top,
                                               float content_width,
                                               float content_height) {
  MuPdfNavigationBounds bounds;
  (void)content_left;
  (void)content_top;
  (void)content_width;
  (void)content_height;
  return bounds;
}

pdf_view_utils::NormalizedRect ComputeMuPdfViewportRect(
    float page_width, float page_height,
    app_flow_utils::MuPdfDocumentKind document_kind, int zoom_index,
    float center_x, float center_y, float content_left, float content_top,
    float content_width, float content_height) {
  pdf_view_utils::NormalizedRect out = {0.0f, 0.0f, 1.0f, 1.0f};
  const MuPdfNavigationBounds nav =
      GetMuPdfNavigationBounds(content_left, content_top, content_width,
                               content_height);
  const float local_center_x =
      std::max(0.0f, std::min(1.0f, (center_x - nav.left) /
                                        std::max(0.0001f, nav.width)));
  const float local_center_y =
      std::max(0.0f, std::min(1.0f, (center_y - nav.top) /
                                        std::max(0.0001f, nav.height)));
  const pdf_view_utils::NormalizedRect local =
      pdf_view_utils::ComputeViewportRect(
          std::max(1.0f, page_width * nav.width),
          std::max(1.0f, page_height * nav.height),
          ComputeEffectiveMuPdfZoom(document_kind, zoom_index),
          (float)kPdfZoomScreenWidth, (float)kPdfZoomScreenHeight,
          local_center_x, local_center_y);

  out.left = nav.left + local.left * nav.width;
  out.top = nav.top + local.top * nav.height;
  out.width = local.width * nav.width;
  out.height = local.height * nav.height;
  return out;
}

static void GetMuPdfPreviewContentBounds(const Book::MuPdfState *mupdf_state,
                                         float *left, float *top,
                                         float *width, float *height) {
  if (!left || !top || !width || !height)
    return;
  if (mupdf_state && BitmapCacheValid(mupdf_state->current_preview,
                                      mupdf_state->current_preview.page)) {
    *left = mupdf_state->current_preview.left;
    *top = mupdf_state->current_preview.top;
    *width = mupdf_state->current_preview.width;
    *height = mupdf_state->current_preview.height;
    return;
  }
  *left = 0.0f;
  *top = 0.0f;
  *width = 1.0f;
  *height = 1.0f;
}

pdf_view_utils::NormalizedRect ComputeCurrentMuPdfViewport(
    const Book::MuPdfState *mupdf_state) {
  float left = 0.0f;
  float top = 0.0f;
  float width = 1.0f;
  float height = 1.0f;
  GetMuPdfPreviewContentBounds(mupdf_state, &left, &top, &width, &height);
  const MuPdfNavigationBounds nav =
      GetMuPdfNavigationBounds(left, top, width, height);
  const float local_center_x =
      std::max(0.0f, std::min(1.0f,
          (mupdf_state->viewport.center_x - nav.left) /
              std::max(0.0001f, nav.width)));
  const float local_center_y =
      std::max(0.0f, std::min(1.0f,
          (mupdf_state->viewport.center_y - nav.top) /
              std::max(0.0001f, nav.height)));
  const pdf_view_utils::NormalizedRect local =
      pdf_view_utils::ComputeViewportRect(
          std::max(1.0f, mupdf_state->page_width * nav.width),
          std::max(1.0f, mupdf_state->page_height * nav.height),
          ComputeEffectiveMuPdfZoom(mupdf_state->document_kind,
                                    mupdf_state->viewport.zoom_index),
          (float)mupdf_state->target_top_width,
          (float)mupdf_state->target_top_height, local_center_x,
          local_center_y);
  pdf_view_utils::NormalizedRect out;
  out.left = nav.left + local.left * nav.width;
  out.top = nav.top + local.top * nav.height;
  out.width = local.width * nav.width;
  out.height = local.height * nav.height;
  return out;
}

bool Book::ChangeMuPdfZoom(int delta) {
  if (!IsPdf() || !mupdf_state || delta == 0)
    return false;
  if (!fixed_layout_viewport_utils::StepZoom(&mupdf_state->viewport, delta,
                                             mupdf_state->is_new_3ds))
    return false;
  UpdateMuPdfCachesForZoom(mupdf_state);
  return true;
}

bool Book::MoveMuPdfViewportToPreview(int touch_x, int touch_y) {
  if (!IsPdf() || !mupdf_state)
    return false;
  float preview_source_width = mupdf_state->page_width;
  float preview_source_height = mupdf_state->page_height;
  if (mupdf_state->current_preview.bitmap_width > 0 &&
      mupdf_state->current_preview.bitmap_height > 0) {
    preview_source_width = (float)mupdf_state->current_preview.bitmap_width;
    preview_source_height = (float)mupdf_state->current_preview.bitmap_height;
  }
  const pdf_view_utils::PreviewLayout preview =
      pdf_view_utils::ComputePreviewLayoutInBounds(
          preview_source_width, preview_source_height,
          kPdfPreviewPadding, kPdfPreviewPadding,
          mupdf_state->target_bottom_width - 2 * kPdfPreviewPadding,
          mupdf_state->target_bottom_height - 2 * kPdfPreviewPadding);
  return fixed_layout_viewport_utils::MoveViewportToPreview(
      &mupdf_state->viewport, preview,
      ComputeCurrentMuPdfViewport(mupdf_state), touch_x, touch_y);
}

bool Book::TranslateMuPdfViewport(float dx, float dy) {
  if (!IsPdf() || !mupdf_state)
    return false;
  return fixed_layout_viewport_utils::PanViewport(&mupdf_state->viewport, dx,
                                                  dy);
}

void Book::SetMuPdfViewportInteraction(bool active) {
  if (!IsPdf() || !mupdf_state)
    return;
  mupdf_state->viewport.interaction_active = active;
}

void Book::ResetMuPdfViewport() {
  if (!IsPdf() || !mupdf_state)
    return;
  fixed_layout_viewport_utils::ResetViewport(
      &mupdf_state->viewport,
      (GetPrefs() && GetPrefs()->fixed_layout_rtl)
          ? fixed_layout_viewport_utils::PAGE_TURN_RIGHT_TO_LEFT
          : fixed_layout_viewport_utils::PAGE_TURN_LEFT_TO_RIGHT);
}

bool Book::JumpMuPdfChapter(int delta) {
  if (!IsPdf())
    return false;
  const int page = fixed_layout_viewport_utils::FindChapterPage(
      chapters, GetPosition(), delta);
  if (page < 0)
    return false;
  SetPosition(page);
  return true;
}
