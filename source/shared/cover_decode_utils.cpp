/*
    3dslibris - cover_decode_utils.cpp
    Shared cover-thumbnail decoder for raster cover bytes (JPEG/PNG/GIF/ICO).
    Replaces the previous DecodeAndScaleToCover copies in mobi_cover_extract,
    fb2, and similar format files.
*/

#include "shared/cover_decode_utils.h"

#include <algorithm>
#include <climits>
#include <new>
#include <vector>

#include "book/book.h"
#include "book/cover_layout_constants.h"
#include "shared/aspect_fit_utils.h"
#include "shared/fixed_layout_perf.h"
#include "shared/ico_image_utils.h"
#include "shared/image_scale_utils.h"
#include "shared/stb_image_gif_utils.h"
#include "stb_image.h"
#ifdef __3DS__
#include "formats/common/raster_image_decode.h"
#include "formats/common/fixed_layout_blit_utils.h"
#endif

namespace cover_decode_utils {

namespace {

// JPEG/PNG/GIF through the platform decoder.
bool DecodeRasterToCoverThumb(Book *book, const unsigned char *data,
                              std::size_t size, int max_dimension) {
  if (!book || !data || size == 0 || size > (std::size_t)INT_MAX)
    return false;

  int img_w = 0;
  int img_h = 0;
  int channels = 0;
  const uint64_t header_start = fixed_perf::Now();
  if (!stbi_info_from_memory(data, (int)size, &img_w, &img_h, &channels) ||
      img_w <= 0 || img_h <= 0 ||
      (max_dimension > 0 && (img_w > max_dimension || img_h > max_dimension))) {
    fixed_perf::Record(book, -1, -1, "cover.header",
                       fixed_perf::Now() - header_start, 0, size, img_w, img_h);
    return false;
  }
  fixed_perf::Record(book, -1, -1, "cover.header",
                     fixed_perf::Now() - header_start, 1, size, img_w, img_h);
  const aspect_fit_utils::Placement placement =
      aspect_fit_utils::FitInsideBox(
          0, 0, cover_layout::kBrowserCoverThumbWidth,
          cover_layout::kBrowserCoverThumbHeight, img_w, img_h, false);
  fixed_perf::SampleMemory(book, -1, -1, "cover.before_decode");
  fixed_perf::Timer decode_timer(book, -1, -1, "cover.decode");
#ifdef __3DS__
  raster_image::Bitmap bitmap;
  const char *error = NULL;
  const bool decoded = raster_image::Decode(
      data, size, placement.width, placement.height, 0xffff, &bitmap, &error);
  decode_timer.End(decoded, size, bitmap.width, bitmap.height);
  fixed_perf::SampleMemory(book, -1, -1, "cover.after_decode");
  if (!decoded)
    return false;
#else
  unsigned char *pixels = stb_image_gif_utils::LoadFromMemory(
      data, (int)size, &img_w, &img_h, &channels, 3);
  decode_timer.End(pixels != nullptr, size, img_w, img_h);
  fixed_perf::SampleMemory(book, -1, -1, "cover.after_decode");
  if (!pixels)
    return false;

  if (img_w <= 0 || img_h <= 0 ||
      (max_dimension > 0 && (img_w > max_dimension || img_h > max_dimension))) {
    stbi_image_free(pixels);
    return false;
  }
#endif

  const int final_w = placement.width;
  const int final_h = placement.height;
  if (final_w <= 0 || final_h <= 0) {
#ifndef __3DS__
    stbi_image_free(pixels);
#endif
    return false;
  }
  u16 *new_pixels = new (std::nothrow) u16[(std::size_t)final_w * final_h];
  if (!new_pixels) {
#ifndef __3DS__
    stbi_image_free(pixels);
#endif
    return false;
  }
  fixed_perf::SampleMemory(book, -1, -1, "cover.thumbnail_allocated");
#ifdef __3DS__
  // MuPDF decodes JPEG at reduced DCT resolution; the bounded raster decoder
  // also composes transparency onto paper and retains only the first GIF frame.
  // Copy/round into Book's existing new[] ownership, never retain decoder memory.
  fixed_layout_blit_utils::BlitRgb565SurfaceScaledCrop(
      new_pixels, final_w, final_w, final_h, 0, 0, final_w, final_h,
      bitmap.pixels.get(), bitmap.PixelCount(), bitmap.width, bitmap.height,
      0, 0, bitmap.width, bitmap.height, true);
#else
  if (!image_scale_utils::ScaleRgbToRgb565Bilinear(
          pixels, img_w, img_h, final_w, final_h, new_pixels)) {
    delete[] new_pixels;
    stbi_image_free(pixels);
    return false;
  }

  stbi_image_free(pixels);
#endif

  delete[] book->coverPixels;
  book->coverPixels = new_pixels;
  book->coverWidth = final_w;
  book->coverHeight = final_h;
  fixed_perf::Record(book, -1, -1, "cover.thumbnail", 0, 1,
                     (std::size_t)final_w * final_h * sizeof(u16),
                     final_w, final_h);
  fixed_perf::SampleMemory(book, -1, -1, "cover.committed");
  return true;
}

// Tries the directory entries best first until one decodes. PNG payloads go
// to the raster decoder (never back into this function); DIB payloads are
// composed over white and scaled like any other cover.
bool DecodeIcoToCoverThumb(Book *book, const unsigned char *data,
                           std::size_t size, int max_dimension) {
  std::vector<ico_image_utils::Entry> entries;
  ico_image_utils::ParseDirectory(data, size, &entries);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const ico_image_utils::Entry &entry = entries[i];
    const unsigned char *payload = data + entry.offset;
    if (ico_image_utils::HasPngSignature(payload, entry.size)) {
      if (DecodeRasterToCoverThumb(book, payload, entry.size, max_dimension))
        return true;
      continue;
    }
    int img_w = 0;
    int img_h = 0;
    unsigned char *rgb =
        ico_image_utils::DecodeDib(data, size, entry, &img_w, &img_h);
    if (!rgb)
      continue;
    if (max_dimension > 0 && (img_w > max_dimension || img_h > max_dimension)) {
      delete[] rgb;
      continue;
    }
    const aspect_fit_utils::Placement placement =
        aspect_fit_utils::FitInsideBox(
            0, 0, cover_layout::kBrowserCoverThumbWidth,
            cover_layout::kBrowserCoverThumbHeight, img_w, img_h, false);
    u16 *new_pixels = placement.width > 0 && placement.height > 0
                          ? new (std::nothrow)
                                u16[(std::size_t)placement.width * placement.height]
                          : NULL;
    const bool scaled =
        new_pixels &&
        image_scale_utils::ScaleRgbToRgb565Bilinear(
            rgb, img_w, img_h, placement.width, placement.height, new_pixels);
    delete[] rgb;
    if (!scaled) {
      delete[] new_pixels;
      continue;
    }
    delete[] book->coverPixels;
    book->coverPixels = new_pixels;
    book->coverWidth = placement.width;
    book->coverHeight = placement.height;
    return true;
  }
  return false;
}

} // namespace

bool DecodeImageToCoverThumb(Book *book, const unsigned char *data,
                             std::size_t size, int max_dimension) {
  if (!book || !data || size == 0 || size > (std::size_t)INT_MAX)
    return false;
  if (ico_image_utils::IsIco(data, size))
    return DecodeIcoToCoverThumb(book, data, size, max_dimension);
  return DecodeRasterToCoverThumb(book, data, size, max_dimension);
}

} // namespace cover_decode_utils
