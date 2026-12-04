// SPDX-License-Identifier: AGPL-3.0-or-later

#include "formats/djvu/djvu_document.h"

#include "libdjvu/ddjvuapi.h"
#include "shared/fixed_layout_perf.h"

#include <algorithm>
#include <stdlib.h>
#include <string.h>

namespace {

// libdjvu keeps decoded files in an LRU cache. Pages are rendered once and
// dropped; the cache only has to hold the shared-dictionary files of a
// bundled document, which about ten consecutive pages reference (decoding one
// costs more than decoding the page itself).
const unsigned long kDjvuCacheBytes = 256ul * 1024ul;
// A page bitmap above this is refused instead of risking the heap.
const size_t kMaxDjvuBitmapBytes = 24u * 1024u * 1024u;
// Rows rendered per ddjvu_page_render call. Each call allocates a 24-bit
// strip inside libdjvu, so this bounds the transient memory.
const int kDjvuBandRows = 96;
const int kMaxDjvuPages = 65535;
const int kMaxDjvuPageDimension = 65535;

} // namespace

DjvuDocument::DjvuDocument()
    : context_(0), document_(0), page_(0), page_count_(0), loaded_index_(-1),
      path_(), last_error_() {}

DjvuDocument::~DjvuDocument() { Close(); }

void DjvuDocument::SetError(const char *message) {
  last_error_ = message ? message : "";
}

void DjvuDocument::DrainMessages() {
  if (!context_)
    return;
  const ddjvu_message_t *message;
  while ((message = ddjvu_message_peek(context_)) != 0) {
    if (message->m_any.tag == DDJVU_ERROR && message->m_error.message &&
        last_error_.empty()) {
      last_error_ = message->m_error.message;
    }
    ddjvu_message_pop(context_);
  }
}

void DjvuDocument::ReleasePage() {
  if (page_) {
    ddjvu_page_release(page_);
    page_ = 0;
  }
  loaded_index_ = -1;
  // The libdjvu file cache survives between pages (shared dictionaries);
  // Close() clears it.
  if (context_)
    DrainMessages();
}

void DjvuDocument::Close() {
  ReleasePage();
  if (document_) {
    ddjvu_document_release(document_);
    document_ = 0;
  }
  if (context_) {
    DrainMessages();
    // Drops the cached files and the parked SD file handle.
    ddjvu_cache_clear(context_);
    ddjvu_context_release(context_);
    context_ = 0;
  }
  page_count_ = 0;
}

void DjvuDocument::Suspend() {
  const int pages = page_count_;
  Close();
  page_count_ = pages;
}

DjvuDocument::OpenResult DjvuDocument::Open(const std::string &path) {
  Close();
  last_error_.clear();
  path_ = path;

  context_ = ddjvu_context_create("3dslibris");
  if (!context_) {
    SetError("djvu context unavailable");
    return kOpenNoMemory;
  }
  ddjvu_cache_set_size(context_, kDjvuCacheBytes);

  document_ = ddjvu_document_create_by_filename_utf8(context_, path.c_str(), 1);
  if (!document_) {
    DrainMessages();
    if (last_error_.empty())
      SetError("djvu document unavailable");
    Close();
    return kOpenFailed;
  }
  DrainMessages();

  // libdjvu's init work runs synchronously, so the document is either ready or
  // failed by now. Anything still "started" would need a thread we do not have.
  const ddjvu_status_t status = ddjvu_document_decoding_status(document_);
  if (status != DDJVU_JOB_OK) {
    if (last_error_.empty())
      SetError("not a readable djvu document");
    Close();
    return kOpenFailed;
  }

  const ddjvu_document_type_t type = ddjvu_document_get_type(document_);
  if (type == DDJVU_DOCTYPE_INDIRECT || type == DDJVU_DOCTYPE_OLD_INDEXED) {
    SetError("multi-file djvu documents are not supported");
    Close();
    return kOpenIndirect;
  }
  if (type == DDJVU_DOCTYPE_UNKNOWN) {
    SetError("unknown djvu document type");
    Close();
    return kOpenFailed;
  }

  const int pages = ddjvu_document_get_pagenum(document_);
  if (pages <= 0) {
    SetError("djvu document has no pages");
    Close();
    return kOpenEmpty;
  }
  page_count_ = std::min(pages, kMaxDjvuPages);
  return kOpenOk;
}

bool DjvuDocument::LoadPage(int index, int *width, int *height) {
  ReleasePage();
  if (width)
    *width = 0;
  if (height)
    *height = 0;
  if (!document_ && page_count_ > 0 && !path_.empty()) {
    // Reopen after Suspend(). The caller's page table was built for `pages`;
    // a failed or changed file keeps the count so a later call can retry.
    const int pages = page_count_;
    const std::string path = path_;
    if (Open(path) != kOpenOk || page_count_ != pages) {
      Close();
      page_count_ = pages;
      if (last_error_.empty())
        SetError("djvu document changed or unavailable");
      return false;
    }
  }
  if (!document_ || index < 0 || index >= page_count_) {
    SetError("djvu page out of range");
    return false;
  }
  last_error_.clear();

  page_ = ddjvu_page_create_by_pageno(document_, index);
  DrainMessages();
  if (!page_) {
    if (last_error_.empty())
      SetError("djvu page unavailable");
    return false;
  }
  if (ddjvu_page_decoding_status(page_) != DDJVU_JOB_OK) {
    if (last_error_.empty())
      SetError("djvu page failed to decode");
    ReleasePage();
    return false;
  }

  const int w = ddjvu_page_get_width(page_);
  const int h = ddjvu_page_get_height(page_);
  if (w <= 0 || h <= 0 || w > kMaxDjvuPageDimension ||
      h > kMaxDjvuPageDimension) {
    SetError("djvu page has an invalid size");
    ReleasePage();
    return false;
  }
  loaded_index_ = index;
  if (width)
    *width = w;
  if (height)
    *height = h;
  return true;
}

bool DjvuDocument::RenderLoadedPage(int dst_width, int dst_height,
                                    CbzBitmap *out) {
  if (!out)
    return false;
  out->width = 0;
  out->height = 0;
  out->pixels.clear();
  if (!page_ || dst_width <= 0 || dst_height <= 0) {
    SetError("no djvu page loaded");
    return false;
  }
  if ((size_t)dst_width * (size_t)dst_height * sizeof(uint16_t) >
      kMaxDjvuBitmapBytes) {
    SetError("djvu page too large to render");
    return false;
  }

  // std::vector cannot report allocation failure without exceptions, so probe
  // the heap first and fail the page cleanly instead of aborting.
  const size_t bitmap_bytes =
      (size_t)dst_width * (size_t)dst_height * sizeof(uint16_t);
  void *probe = malloc(bitmap_bytes);
  if (!probe) {
    SetError("not enough memory for djvu page");
    return false;
  }
  free(probe);

  out->pixels.assign((size_t)dst_width * (size_t)dst_height, 0xFFFFu);
  uint16_t *const pixels = &out->pixels[0];
  const unsigned long row_bytes = (unsigned long)dst_width * sizeof(uint16_t);

  unsigned int masks[3] = {0xF800u, 0x07E0u, 0x001Fu};
  ddjvu_format_t *format = ddjvu_format_create(DDJVU_FORMAT_RGBMASK16, 3, masks);
  if (!format) {
    SetError("djvu pixel format unavailable");
    out->pixels.clear();
    return false;
  }
  // Rows and rectangles both run top to bottom (the DjVu default is bottom up).
  ddjvu_format_set_row_order(format, 1);
  ddjvu_format_set_y_direction(format, 1);

  ddjvu_rect_t page_rect;
  page_rect.x = 0;
  page_rect.y = 0;
  page_rect.w = (unsigned int)dst_width;
  page_rect.h = (unsigned int)dst_height;

  bool ok = true;
  for (int y = 0; y < dst_height && ok; y += kDjvuBandRows) {
    ddjvu_rect_t band = page_rect;
    band.y = y;
    band.h = (unsigned int)std::min(kDjvuBandRows, dst_height - y);
    // The destination pointer is the first row of this band; with row order
    // top-to-bottom the strip lands directly in the final bitmap.
    char *const dst =
        reinterpret_cast<char *>(pixels) + (size_t)y * (size_t)row_bytes;
    ok = ddjvu_page_render(page_, DDJVU_RENDER_COLOR, &page_rect, &band,
                           format, row_bytes, dst) != 0;
  }
  ddjvu_format_release(format);
  DrainMessages();

  if (!ok) {
    SetError("djvu render failed");
    out->pixels.clear();
    return false;
  }
  out->width = dst_width;
  out->height = dst_height;
  return true;
}

bool DecodeDjvuPage(DjvuDocument *document, int page_index, int zoom_index,
                    int target_width, int target_height, CbzDecodedPage *out,
                    int *used_zoom_index) {
  if (used_zoom_index)
    *used_zoom_index = -1;
  if (!document || !out)
    return false;
  out->original_width = 0;
  out->original_height = 0;
  out->source_bitmap = CbzBitmap();

  int width = 0;
  int height = 0;
  fixed_perf::SampleMemory(document, page_index, zoom_index, "djvu.before_load");
  fixed_perf::Timer perf_load(document, page_index, zoom_index, "djvu.load_page");
  if (!document->LoadPage(page_index, &width, &height)) {
    perf_load.End(0);
    return false;
  }
  perf_load.End(1, 0, width, height);
  // Peak of the decode: the page's wavelet/mask data is resident right now.
  fixed_perf::SampleMemory(document, page_index, zoom_index, "djvu.page_loaded");

  // The page is decoded once; only the (memory-hungry) render step is retried
  // at lower zoom levels, like the image fallback of the CBZ reader.
  bool ok = false;
  for (int zoom = zoom_index; zoom >= 0 && !ok; --zoom) {
    int dst_width = 1;
    int dst_height = 1;
    ComputeCbzDecodeTarget(width, height, zoom, target_width, target_height,
                           &dst_width, &dst_height);
    fixed_perf::Timer perf_render(document, page_index, zoom, "djvu.render");
    ok = document->RenderLoadedPage(dst_width, dst_height, &out->source_bitmap);
    perf_render.End(ok ? 1 : 0, out->source_bitmap.pixels.size() * 2, dst_width,
                    dst_height);
    if (ok && used_zoom_index)
      *used_zoom_index = zoom;
  }
  fixed_perf::SampleMemory(document, page_index, zoom_index, "djvu.rendered");
  document->ReleasePage();
  fixed_perf::SampleMemory(document, page_index, zoom_index, "djvu.released");
  if (!ok)
    return false;
  out->original_width = width;
  out->original_height = height;
  return true;
}
