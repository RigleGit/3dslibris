/*
    3dslibris - spread_carry.h

    A page whose first screen holds content and whose second screen is still
    free, held back from the book so the next full-page image can take that
    screen. The parser creates one per spine document, so the owner of the
    spine loop keeps the carry between documents.
*/

#pragma once

#include "book/page_search_data.h"

#include <stdint.h>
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
  SpreadCarry()
      : pending(false), flushed_in_doc(false), second_screen_open(false) {}
  void Clear() {
    pending = false;
    flushed_in_doc = false;
    second_screen_open = false;
    buf.clear();
    events.clear();
  }
};
