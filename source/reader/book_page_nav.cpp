/*
    3dslibris - book_page_nav.cpp
    New 3DS reader module by Rigle.

    Summary:
    - Shared page-navigation primitives extracted from reader/app_book.cpp.
    - Used by fixed-layout input, reflowable input, and the book-open flow.
*/

#include "reader/book_page_nav.h"

#include <3ds.h>

#include "book/book.h"
#include "book/book_renderer.h"
#include "reader/page_prerender.h"
#include "ui/text.h"

namespace book_nav {

void DrawPage(Book *book, Text *ts) {
  if (!book || !ts || book->GetPageCount() == 0)
    return;
  // A page pre-rendered while idle is swapped in only when its whole key
  // matches; anything else (or verify mode) takes the normal draw.
  if (page_prerender::TryUse(book, ts))
    return;
  book_renderer::DrawCurrentView(book, ts);
  page_prerender::AfterNormalDraw(book, ts);
}

bool Jump(Book *book, uint16_t page, bool can_return, bool turn) {
  if (!book || book->GetPageCount() == 0)
    return false;
  if (page >= book->GetPageCount())
    page = book->GetPageCount() - 1;
  const bool moved = page != book->GetPosition();
  if (can_return && moved && !book->IsFixedLayout())
    book->GetNavBackStack().Push((uint16_t)book->GetPosition());
  if (book->IsCbz())
    book->ResetCbzFailureState();
  book->SetPosition(page);
  // After SetPosition, which would time a jump to the next page as reading.
  if (moved && !turn)
    book->ResetReadingPaceEstimate();
  book->ClearFocusedInlineLink();
  if (moved && book->IsFixedLayout())
    book_renderer::ResetFixedLayoutViewportForNavigation(book);
  return true;
}

void DrawArrival(Book *book, Text *ts) {
  // While the target page is still being read from the cache, position stays
  // on the old page: redrawing it would repeat identical pixels. The reader
  // pump draws the target as soon as it becomes resident.
  if (!book->HasPendingReflowNavigation() || !book->HasPendingReflowPageRead())
    DrawPage(book, ts);
}

bool TurnPage(Book *book, Text *ts, uint16_t *pagecurrent, uint16_t pagecount,
              int delta, bool draw) {
  if (!book || !ts || !pagecurrent || pagecount == 0)
    return false;
  if (delta < 0) {
    if (*pagecurrent == 0)
      return false;
  } else if (*pagecurrent >= pagecount - 1) {
    return false;
  }
  *pagecurrent = (uint16_t)((int)*pagecurrent + delta);
  if (!Jump(book, *pagecurrent, false, true))
    return false;
  if (draw)
    DrawArrival(book, ts);
  return true;
}

bool AdvancePage(Book *book, Text *ts, uint16_t *pagecurrent,
                 uint16_t *pagecount, bool *status_dirty) {
  if (!book || !ts || !pagecurrent || !pagecount || !status_dirty)
    return false;
  if (TurnPage(book, ts, pagecurrent, *pagecount, 1)) {
    *status_dirty = true;
    return true;
  }
  return false;
}

} // namespace book_nav
