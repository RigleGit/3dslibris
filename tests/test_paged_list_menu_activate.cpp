// Choosing a chapter or bookmark frames a zoomed page like the D-pad jump:
// reset when the page changes, untouched when it is already shown.
#include <cassert>
#include <cstdio>
#include <stdint.h>
#include <string>
#include <vector>

typedef unsigned short u16;
#define DBG_LOGF(...) ((void)0)

struct Text {};
struct NavStack {
  std::vector<u16> pages;
  void Push(u16 page) { pages.push_back(page); }
};
struct Book {
  bool fixed = true;
  int position = 3, resets = 0, draws = 0;
  NavStack back;
  u16 GetPageCount() const { return 10; }
  bool IsFixedLayout() const { return fixed; }
  int GetPosition() const { return position; }
  void SetPosition(int page) { position = page; }
  NavStack &GetNavBackStack() { return back; }
  bool IsCbz() const { return false; }
  void ResetCbzFailureState() {}
  void ClearFocusedInlineLink() {}
  void ResetReadingPaceEstimate() {}
};
namespace book_renderer {
void ResetFixedLayoutViewportForNavigation(Book *book) {
  assert(book->draws == 0 && "reset before drawing");
  ++book->resets;
}
void DrawCurrentView(Book *book, Text *) { ++book->draws; }
}
struct Context {
  void ShowCurrentBookView() {}
  void RequestStatusRedraw() {}
};
class PagedListMenu {
public:
  Book *current_book_ = nullptr;
  std::vector<int> buttons{1};
  std::vector<u16> target_pages;
  u16 selected = 0;
  std::string header_title;
  void *status_reporter = nullptr;
  Text *ts = nullptr;
  Context context_;
  bool ResolveTargetPage(u16, u16 *) { return true; }
  void ActivateSelected();
};

#include "jump_owner.inc"
#include "activate_owner.inc"

static void Check(const char *label, bool fixed, u16 target, int resets) {
  Book book;
  book.fixed = fixed;
  PagedListMenu menu;
  menu.current_book_ = &book;
  menu.target_pages.push_back(target);
  menu.ActivateSelected();
  if (book.resets != resets) {
    fprintf(stderr, "%s: expected %d resets, got %d\n", label, resets,
            book.resets);
    assert(false);
  }
  assert(book.draws == 1);
  // Only a reflowable jump that moves can be undone with X.
  const bool undo = !fixed && book.position != 3;
  assert(book.back.pages.size() == (undo ? 1u : 0u));
  assert(!undo || book.back.pages[0] == 3);
}

int main() {
  Check("other page", true, 7, 1);
  Check("page already shown", true, 3, 0);
  Check("target clamped to last page", true, 20, 1);
  Check("reflowable", false, 7, 0);
  puts("PASS: index jumps reset the fixed-layout viewport like the D-pad");
}
