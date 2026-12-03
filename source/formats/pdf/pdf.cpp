// SPDX-License-Identifier: AGPL-3.0-or-later

#include "formats/pdf/pdf.h"

#include "book/book.h"
#include "formats/mupdf/mupdf_document.h"
#include "formats/pdf/pdf_cover_utils.h"

#include <cstring>
#include <new>
#include <vector>

namespace {

static bool AssignCoverFromRgb565(Book *book, const uint16_t *src, int dst_w,
                                  int dst_h) {
  if (!book || !src || dst_w <= 0 || dst_h <= 0)
    return false;
  u16 *pixels = new (std::nothrow) u16[(size_t)dst_w * (size_t)dst_h];
  if (!pixels)
    return false;
  memcpy(pixels, src, (size_t)dst_w * (size_t)dst_h * sizeof(u16));
  delete[] book->coverPixels;
  book->coverPixels = pixels;
  book->coverWidth = dst_w;
  book->coverHeight = dst_h;
  return true;
}

} // namespace

uint8_t ParsePdfFile(Book *book, const char *path) {
  return ParseMuPdfFile(book, path);
}

uint8_t IndexPdfMetadata(Book *book, const char *path) {
  return IndexMuPdfMetadata(book, path);
}

int pdf_extract_cover(Book *book, const std::string &pdfpath) {
  if (!book || pdfpath.empty())
    return 1;
  std::vector<uint16_t> thumb;
  int w = 0, h = 0;
  const int rc = pdf_cover::RenderPdfCoverThumbnail(pdfpath, &thumb, &w, &h);
  if (rc != 0)
    return rc;
  return AssignCoverFromRgb565(book, thumb.data(), w, h) ? 0 : 7;
}
