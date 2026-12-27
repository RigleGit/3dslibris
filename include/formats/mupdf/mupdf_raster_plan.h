#pragma once
// How much of a PDF page the single raster holds, and when it can be reused.
#include "formats/common/pdf_view_utils.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace mupdf_raster_plan {

// The wide top screen takes two samples along its 400 px axis.
inline float WideDensity(bool wide_top, int axis_pixels) {
  return wide_top && axis_pixels == 400 ? 2.0f : 1.0f;
}

// Keep one current-page raster. New3DS can retain up to 8 MiB of RGB565
// pixels; Old3DS keeps its existing 2 MiB ceiling.
inline size_t PixelLimit(bool new3ds) {
  return new3ds ? 4u * 1024u * 1024u : 1024u * 1024u;
}

// True when a raster of that part of the page spans the viewport.
inline bool Spans(float left, float top, float width, float height,
                  const pdf_view_utils::NormalizedRect &viewport) {
  const float epsilon = 0.000001f;
  return left <= viewport.left + epsilon && top <= viewport.top + epsilon &&
         left + width >= viewport.left + viewport.width - epsilon &&
         top + height >= viewport.top + viewport.height - epsilon;
}

// The part of the page to rasterize for `viewport`. page_width and page_height
// are in pixels at the render scale, before the wide-screen density.
inline pdf_view_utils::NormalizedRect
ChooseRegion(const pdf_view_utils::NormalizedRect &viewport, float page_width,
             float page_height, float density_x, float density_y, bool new3ds,
             bool interacting, float zoom) {
  const size_t pixel_limit = PixelLimit(new3ds);
  // Prepare all of the current page at the requested resolution when it fits.
  // New3DS does this before a high-zoom gesture, avoiding tile crossings.
  // Count native-wide samples in the same bounded memory budget.
  const double full_pixels = std::ceil(page_width + 1.0f) *
      std::ceil(page_height + 1.0f) * density_x * density_y;
  if (full_pixels <= (double)pixel_limit &&
      (new3ds || interacting || zoom <= 2.0f))
    return pdf_view_utils::NormalizedRect{0, 0, 1, 1};
  // Page does not fit: grow the tile toward the pixel budget so panning
  // crosses its border less often. Old3DS keeps the tile near the sizes
  // already seen to fit its heap, with a smaller minimum margin: a wide
  // viewport at 1.5x per axis alone reached ~450k samples (1.3 MiB RGB
  // pixmap, ~62 ms upload) and left only ~100 KB of heap on a 2DS XL.
  const double budget = new3ds
      ? 0.9 * (double)pixel_limit
      : std::min(0.9 * (double)pixel_limit, 380000.0);
  return pdf_view_utils::GrowViewportTileRegion(viewport, full_pixels, budget,
                                                new3ds ? 1.5 : 1.3);
}

} // namespace mupdf_raster_plan
