/*
    3dslibris - spread_carry.h

    A page whose first screen holds content and whose second screen is still
    free, held back from the book so the next full-page image can take that
    screen. The parser creates one per spine document, so the owner of the
    spine loop keeps the carry between documents.
*/

#pragma once

#include "book/page_search_data.h"

#include <set>
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

struct SpreadCarry {
  bool pending;
  //! Set when a held page was appended to the book while parsing a document.
  //! That document's own first page is then one later than the page count it
  //! started with.
  bool flushed_in_doc;
  //! The held page already ends with its screen break (a plate filled the
  //! first screen), so a merge must not add another.
  bool second_screen_open;
  std::vector<uint32_t> buf;
  page_search::Events events;
  uint8_t book_pixel_size = 0;
  //! Anchors (docpath, id) met while the page was held. Their content lands
  //! on the page that follows the flush, or on the held page's index after a
  //! merge, so they are registered once that is known.
  std::vector<std::pair<std::string, std::string> > anchors;
  //! Table-of-contents targets, filled by the owner of the spine loop and kept
  //! across Clear(): documents (no fragment) and anchors (with fragment). A
  //! chapter always starts on a new page, so a held page never merges into one.
  std::set<std::string> toc_doc_keys;
  std::set<std::string> toc_anchor_keys;
  SpreadCarry()
      : pending(false), flushed_in_doc(false), second_screen_open(false) {}
  void Clear() {
    pending = false;
    flushed_in_doc = false;
    second_screen_open = false;
    buf.clear();
    events.clear();
    anchors.clear();
  }
};
