#include <cassert>
#include <stdint.h>
#include <memory>
#include <vector>
#include "settings/go_to_page_slider_utils.h"
static unsigned long long osGetTime() { return 1000; }
struct NavStack {
  std::vector<unsigned short> pages;
  void Push(unsigned short page) { pages.push_back(page); }
};
struct Book {
  int position = 5, target = -1, advances = 0;
  bool fail = false, fixed = false;
  int resets = 0, draws = 0;
  NavStack back;
  NavStack &GetNavBackStack() { return back; }
  bool IsCbz() const { return false; }
  void ResetCbzFailureState() {}
  void ClearFocusedInlineLink() {}
  void ResetReadingPaceEstimate() {}
  int GetPageCount() const { return 80; }
  int GetPosition() const { return position; }
  bool IsFixedLayout() const { return fixed; }
  void SetPosition(int page) { if (fixed) position = page; else target = page; }
  bool HasPendingReflowNavigation() const { return target >= 0; }
  int AdvanceReflowPageCache() {
    if (fail) return -1;
    if (++advances == 1) return 1;
    position = target; target = -1; return 0;
  }
};
struct Text {};
struct App {
  Book book;
  bool relayout = true, abort_work = false, returned = false;
  int captured_position = -1;
  std::unique_ptr<Text> ts;
  Book *GetCurrentBook() { return &book; }
  bool BookNeedsRelayout(Book *) { return relayout; }
  bool ShouldAbortWork() { return abort_work; }
  void PrintStatus(const char *) {}
  void ReturnFromPrefs() { returned = true; captured_position = book.position; }
  void ShowCurrentBookView() { assert(book.fixed); }
  void RequestStatusRedraw() { assert(book.fixed); }
};
namespace book_renderer {
void ResetFixedLayoutViewportForNavigation(Book *book) {
  assert(book->fixed);
  ++book->resets;
}
void DrawCurrentView(Book *book, Text *) { assert(book->fixed); ++book->draws; }
}
class GoToPageDialog {
public:
  App &app_;
  bool open_ = true;
  int target_page_ = 70;
  explicit GoToPageDialog(App &app) : app_(app) {}
  bool Confirm();
};
#include "jump_owner.inc"
#include "go_to_confirm_owner.inc"
int main() {
  App success;
  GoToPageDialog dialog(success);
  assert(dialog.Confirm());
  assert(success.returned && success.captured_position == 70 && !dialog.open_);
  assert(success.book.back.pages.empty()); // go-to-page leaves X as it was
  App failed;
  failed.book.fail = true;
  GoToPageDialog failed_dialog(failed);
  assert(!failed_dialog.Confirm() && !failed.returned && failed_dialog.open_);
  App suspended;
  suspended.abort_work = true;
  GoToPageDialog suspended_dialog(suspended);
  assert(!suspended_dialog.Confirm() && !suspended.returned && suspended_dialog.open_);
  // Zoomed PDF/CBZ: only a page change moves the framing, as with the D-pad.
  for (int target : {70, 5}) {
    App fixed;
    fixed.book.fixed = true;
    fixed.relayout = false;
    GoToPageDialog fixed_dialog(fixed);
    fixed_dialog.target_page_ = target;
    assert(fixed_dialog.Confirm() && !fixed_dialog.open_);
    assert(fixed.book.position == target && fixed.book.draws == 1);
    assert(fixed.book.resets == (target == 5 ? 0 : 1));
    assert(fixed.book.back.pages.empty());
  }
}
