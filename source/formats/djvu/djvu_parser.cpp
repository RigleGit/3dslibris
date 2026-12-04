// SPDX-License-Identifier: AGPL-3.0-or-later

#include "formats/djvu/djvu_parser.h"

#include "book/book.h"
#include "book/cover_layout_constants.h"
#include "formats/cbz/cbz_document.h"
#include "formats/common/book_error.h"
#include "formats/djvu/djvu_document.h"
#include "shared/aspect_fit_utils.h"
#include "shared/debug_log.h"
#include "shared/fixed_layout_perf.h"

#include <3ds.h>
#include <new>
#include <vector>

namespace {

bool DetectNew3ds() {
  bool is_new_3ds = false;
  APT_CheckNew3DS(&is_new_3ds);
  return is_new_3ds;
}

uint8_t ErrorForOpen(DjvuDocument::OpenResult result) {
  switch (result) {
  case DjvuDocument::kOpenIndirect:
    return BOOK_ERR_UNSUPPORTED;
  case DjvuDocument::kOpenNoMemory:
    return 1;
  case DjvuDocument::kOpenEmpty:
  case DjvuDocument::kOpenFailed:
  case DjvuDocument::kOpenOk:
  default:
    return BOOK_ERR_CORRUPT;
  }
}

} // namespace

namespace djvu_parser {

uint8_t Parse(Book *book, const char *path) {
  if (!book || !path)
    return 255;
  const uint64_t perf_open_start = fixed_perf::Now();

  DjvuDocument *document = new (std::nothrow) DjvuDocument();
  if (!document)
    return 1;
  const DjvuDocument::OpenResult result = document->Open(path);
  if (result != DjvuDocument::kOpenOk) {
    DBG_LOGF_CAT(book->GetStatusReporter(), DBG_LEVEL_WARN, DBG_CAT_RENDER,
                 "DJVU open failed path=%s reason=%s", path,
                 document->LastError());
    delete document;
    fixed_perf::Document(book, "DJVU_OPEN", path);
    fixed_perf::Record(book, -1, -1, "djvu.open_failed",
                       fixed_perf::Now() - perf_open_start, 0);
    return ErrorForOpen(result);
  }

  // The CBZ viewer only needs one entry per page; they carry no path.
  std::vector<CbzPageEntry> entries((size_t)document->PageCount());

  book->ClearChapters();
  book->ClearTocConfidence();
  // The viewer state takes ownership of the document.
  book->InitCbzView(path, entries, DetectNew3ds(), NULL, document);

  fixed_perf::Document(book, "DJVU_OPEN", path);
  fixed_perf::Record(book, -1, -1, "djvu.open_total",
                     fixed_perf::Now() - perf_open_start, 1);
  return 0;
}

int ExtractCover(Book *book, const std::string &path) {
  if (!book || path.empty())
    return 1;

  const uint64_t start = fixed_perf::Now();
  fixed_perf::SampleMemory(book, 0, -1, "djvu.cover_start");
  int rc = 0;
  {
    DjvuDocument document;
    int width = 0;
    int height = 0;
    CbzBitmap bitmap;
    if (document.Open(path) != DjvuDocument::kOpenOk) {
      rc = 2;
    } else if (!document.LoadPage(0, &width, &height)) {
      rc = 3;
    } else {
      const aspect_fit_utils::Placement fit = aspect_fit_utils::FitInsideBox(
          0, 0, cover_layout::kBrowserCoverThumbWidth,
          cover_layout::kBrowserCoverThumbHeight, width, height, false);
      if (fit.width <= 0 || fit.height <= 0 ||
          !document.RenderLoadedPage(fit.width, fit.height, &bitmap))
        rc = 4;
    }
    document.ReleasePage();
    if (rc == 0 && !AssignCoverFromCbzBitmap(book, bitmap))
      rc = 5;
  }
  fixed_perf::Record(book, 0, -1, "djvu.cover", fixed_perf::Now() - start,
                     rc == 0 ? 1 : 0);
  fixed_perf::SampleMemory(book, 0, -1, "djvu.cover_end");
  return rc;
}

} // namespace djvu_parser
