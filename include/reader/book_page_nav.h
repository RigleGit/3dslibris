/*
    3dslibris - book_page_nav.h
    New 3DS reader module by Rigle.

    Summary:
    - Shared page-navigation primitives used by both fixed-layout and
      reflowable input handlers and by the book-open flow.
*/

#pragma once

#include <stdint.h>

class Book;
class Text;

namespace book_nav {

void DrawPage(Book *book, Text *ts);
// The one way to go to a page (turns, links, menus, search). A page past the end
// is the last one. A move resets the fixed-layout framing and, with can_return
// in a reflowable book, keeps the page left for the back key. Does not draw.
// Only TurnPage sets `turn`: any other move restarts the reading pace.
bool Jump(Book *book, uint16_t page, bool can_return, bool turn = false);
// DrawPage, unless the target is still being read and the old page is on screen.
void DrawArrival(Book *book, Text *ts);
bool TurnPage(Book *book, Text *ts, uint16_t *pagecurrent, uint16_t pagecount,
              int delta, bool draw = true);
bool AdvancePage(Book *book, Text *ts, uint16_t *pagecurrent,
                 uint16_t *pagecount, bool *status_dirty);

} // namespace book_nav
