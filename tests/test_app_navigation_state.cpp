// Mode changes between library, settings and reader. The functions under test
// are extracted from production; App and its collaborators are minimal stubs.
#include "app/app_mode.h"
#include "library/browser_view_utils.h"
#include "shared/orientation_utils.h"
#include "test_assert.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#define DBG_LOG(...) ((void)0)

struct Book {
  std::string name;
  explicit Book(const std::string &n) : name(n) {}
};
struct Text {
  uint16_t *screentop = nullptr;
  void SetTopScreenWideMode(bool) {}
  void MarkScreenDirty(uint16_t *) {}
};
struct Prefs {
  BrowserViewMode browser_view_mode = BROWSER_VIEW_GALLERY;
};
struct App;
struct LibraryController {
  App &app_;
  int layouts = 0;
  explicit LibraryController(App &app) : app_(app) {}
  void LayoutBrowserNavButtons() { ++layouts; }
  void SortBooks();
};
struct App {
  struct {
    AppMode mode = AppMode::Browser;
    struct {
      Book *selected_book = nullptr;
      int page_start = 0;
    } browser;
  } nav_;
  struct {
    unsigned char orientation = 0;
  } reader_layout;
  std::unique_ptr<Text> ts{new Text};
  std::unique_ptr<Prefs> prefs{new Prefs};
  std::unique_ptr<LibraryController> library_controller_{
      new LibraryController(*this)};
  std::vector<Book *> books;
  bool armed = false, consumed = false, focus = false;
  uint64_t started = 0;
  int toggles = 0;

  void SetMode(AppMode mode);
  void ReSortLibraryBooks();
  void SelectBookAndShowPage(Book *book);
  int marquee_resets = 0, dirty = 0;
  void SetSelectedBook(Book *book) { nav_.browser.selected_book = book; }
  int GetBookIndex(Book *book) const {
    for (size_t i = 0; i < books.size(); ++i)
      if (books[i] == book)
        return (int)i;
    return -1;
  }
  void ResetBrowserMarquee() { ++marquee_resets; }
  void MarkBrowserDirty() { ++dirty; }
  AppMode GetMode() const { return nav_.mode; }
  bool ShouldAbortWork() const { return false; }
  void ShowCurrentBookView() { nav_.mode = AppMode::Book; }
  int GetSelectedBookIndex() const {
    for (size_t i = 0; i < books.size(); ++i)
      if (books[i] == nav_.browser.selected_book)
        return (int)i;
    return -1;
  }
  void SetBrowserPageStart(int start) { nav_.browser.page_start = start; }
  bool IsInlineLinkHoldArmed() const { return armed; }
  void SetInlineLinkHoldArmed(bool v) { armed = v; }
  bool IsInlineLinkHoldConsumed() const { return consumed; }
  void SetInlineLinkHoldConsumed(bool v) { consumed = v; }
  void SetInlineLinkHoldStartedAtMs(uint64_t v) { started = v; }
  bool IsInlineLinkFocusActive() const { return focus; }
  void ToggleBookmark() { ++toggles; }
};
void LibraryController::SortBooks() {
  std::sort(app_.books.begin(), app_.books.end(),
            [](Book *a, Book *b) { return a->name < b->name; });
}
#include "app_state.inc"
namespace reader_internal {
#include "reader_state.inc"
}
#include "link_hold.inc"

int main() {
  // A book opened from the settings screen must reach the reader; the formats
  // that parse synchronously used to stay on the settings screen.
  {
    App app;
    app.nav_.mode = AppMode::Prefs;
    reader_internal::LeaveSettingsBeforeOpen(&app);
    reader_internal::EnsureBookMode(&app, nullptr);
    test::ExpectTrue("opening from settings shows the book",
                     app.GetMode() == AppMode::Book);
    app.nav_.mode = AppMode::LibrarySearch;
    reader_internal::LeaveSettingsBeforeOpen(&app);
    test::ExpectTrue("other modes are left alone",
                     app.GetMode() == AppMode::LibrarySearch);
  }
  // The footer buttons are shared, so returning to the library restores them
  // even when an open is cancelled or fails.
  {
    App app;
    app.nav_.mode = AppMode::Opening;
    app.SetMode(AppMode::Browser);
    test::ExpectEq("library footer restored", app.library_controller_->layouts,
                   1);
    app.SetMode(AppMode::Browser);
    test::ExpectEq("no layout without a mode change",
                   app.library_controller_->layouts, 1);
    app.library_controller_.reset();
    app.nav_.mode = AppMode::Opening;
    app.SetMode(AppMode::Browser);
  }
  // After sorting, the library shows the page that holds the selection.
  {
    App app;
    std::vector<std::unique_ptr<Book>> owned;
    for (int i = 0; i < 60; ++i) {
      owned.emplace_back(new Book(std::string(1, (char)('A' + (59 - i)))));
      app.books.push_back(owned.back().get());
    }
    app.nav_.browser.selected_book = app.books[0];
    app.ReSortLibraryBooks();
    const int page =
        browser_view_utils::PageSize(app.prefs->browser_view_mode);
    const int index = app.GetSelectedBookIndex();
    test::ExpectEq("selection moved to the end", index, 59);
    test::ExpectEq("page follows the selection", app.nav_.browser.page_start,
                   index / page * page);
    app.nav_.browser.selected_book = nullptr;
    app.nav_.browser.page_start = 0;
    app.ReSortLibraryBooks();
    test::ExpectEq("no selection keeps the page", app.nav_.browser.page_start,
                   0);
  }
  // Selecting a book from outside the library also turns to its page.
  {
    App app;
    std::vector<std::unique_ptr<Book>> owned;
    for (int i = 0; i < 60; ++i) {
      owned.emplace_back(new Book("b"));
      app.books.push_back(owned.back().get());
    }
    const int page =
        browser_view_utils::PageSize(app.prefs->browser_view_mode);
    app.SelectBookAndShowPage(app.books[50]);
    test::ExpectTrue("book selected",
                     app.nav_.browser.selected_book == app.books[50]);
    test::ExpectEq("its page is shown", app.nav_.browser.page_start,
                   50 / page * page);
    test::ExpectTrue("redrawn", app.dirty > 0 && app.marquee_resets > 0);
    app.SelectBookAndShowPage(nullptr);
    test::ExpectEq("no selection shows the first page",
                   app.nav_.browser.page_start, 0);
  }
  // Releasing Y toggles the bookmark, but only for a press made and released
  // in the reader.
  {
    App app;
    app.nav_.mode = AppMode::Book;
    app.armed = true;
    FinishInlineLinkHold(app, true);
    test::ExpectTrue("holding keeps waiting", app.armed && app.toggles == 0);
    FinishInlineLinkHold(app, false);
    test::ExpectTrue("release toggles once", !app.armed && app.toggles == 1);
    app.armed = true;
    app.nav_.mode = AppMode::Browser;
    FinishInlineLinkHold(app, true);
    test::ExpectTrue("leaving the reader forgets the press",
                     !app.armed && app.toggles == 1);
    app.nav_.mode = AppMode::Book;
    FinishInlineLinkHold(app, false);
    test::ExpectEq("no bookmark on return", app.toggles, 1);
  }
  return 0;
}
