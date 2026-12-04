// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "formats/cbz/cbz_decode.h"
#include "formats/cbz/cbz_types.h"

#include <string>

struct ddjvu_context_s;
struct ddjvu_document_s;
struct ddjvu_page_s;

// Thin owner of one bundled DjVu document (DjVuLibre, ddjvuapi C interface).
//
// libdjvu is built with C++ exceptions and its worker threads run
// synchronously (see third_party/djvulibre/config.h), so every call here
// completes before it returns and no exception can reach the caller. Nothing
// is retained between calls except the document directory: a decoded page is
// released as soon as it has been rendered or released.
class DjvuDocument {
public:
  enum OpenResult {
    kOpenOk = 0,
    kOpenFailed,   // missing file, not DjVu, or unreadable structure
    kOpenIndirect, // multi-file (indirect/indexed) documents are unsupported
    kOpenEmpty,    // valid container without pages
    kOpenNoMemory,
  };

  DjvuDocument();
  ~DjvuDocument();

  OpenResult Open(const std::string &path);
  void Close();
  // Drops every libdjvu object (and with it any SD file handle) but keeps the
  // path: the next LoadPage() reopens the document. Used around HOME/resume.
  void Suspend();
  bool IsOpen() const { return document_ != 0; }
  int PageCount() const { return page_count_; }

  // Decodes page `index` and reports its size in pixels (rotation applied).
  // The decoded page stays resident until ReleasePage() or the next
  // LoadPage().
  bool LoadPage(int index, int *width, int *height);
  // Renders the loaded page scaled to exactly dst_width x dst_height RGB565
  // pixels. Large targets are produced in horizontal bands so the transient
  // libdjvu buffers stay small.
  bool RenderLoadedPage(int dst_width, int dst_height, CbzBitmap *out);
  void ReleasePage();

  const char *LastError() const { return last_error_.c_str(); }

private:
  DjvuDocument(const DjvuDocument &);
  DjvuDocument &operator=(const DjvuDocument &);

  void DrainMessages();
  void SetError(const char *message);

  ddjvu_context_s *context_;
  ddjvu_document_s *document_;
  ddjvu_page_s *page_;
  int page_count_;
  int loaded_index_;
  std::string path_;
  std::string last_error_;
};

// Decodes `page_index` for the CBZ viewer: the bitmap size follows the zoom
// index and target screen box like DecodeCbzPageImageWithContext (never above
// native). A failed render retries at lower zoom indexes; *used_zoom_index is
// the one that succeeded. out->original_* hold the native page size.
bool DecodeDjvuPage(DjvuDocument *document, int page_index, int zoom_index,
                    int target_width, int target_height, CbzDecodedPage *out,
                    int *used_zoom_index);
