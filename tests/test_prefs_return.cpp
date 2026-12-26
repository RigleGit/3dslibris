// Runs the real ShowSettingsView: coming back from a screen opened by a settings
// row keeps that page and row; opening settings from outside starts at page 0.
#include "app/app_mode.h"
#include "settings/prefs_button_ids.h"
#include "test_assert.h"
#include <3ds.h>

struct Book {};

struct App {
  AppMode mode = AppMode::Browser;
  Book *book = nullptr;
  int selected = 0;
  u8 portrait_orientation = 0;
  struct Screen {
    int screenbottom = 0;
    void SetScreen(int) {}
  } screen, *ts = &screen;
  struct FooterButton {
    void Label(const char *) {}
  } buttonprefs;
  void ApplyRenderOrientation(u8) {}
  void SetBookSettingsContext(bool) {}
  void SetPrefsLayoutNoticePending(bool) {}
  Book *GetCurrentBook() const { return book; }
  bool BookNeedsRelayout(Book *) const { return false; }
  AppMode GetMode() const { return mode; }
  void SetMode(AppMode value) { mode = value; }
  int GetPrefsSelectedIndex() const { return selected; }
  void SetPrefsSelectedIndex(int value) { selected = value; }
  void MarkPrefsDirty() {}
};

static int g_book_pages = 3;
static int CurrentBookPrefsPageCount(Book *, bool from_book) {
  return from_book ? g_book_pages : 2;
}

struct SettingsController {
  App app_;
  int prefs_general_page_ = 0;
  u8 rows = 8;
  struct Dialog {
    void Close() {}
  } go_to_page_dialog_;
  u8 PrefsVisibleButtonCount() const { return rows; }
  void PrefsRefreshButton(int) {}
  void ShowSettingsView(bool from_book);
};

#include "prefs_return_under_test.inc"

static SettingsController Open(AppMode from, bool from_book, int page, int row) {
  SettingsController c;
  c.app_.mode = from;
  c.prefs_general_page_ = page;
  c.app_.selected = row;
  c.ShowSettingsView(from_book);
  test::ExpectTrue("settings is shown", c.app_.mode == AppMode::Prefs);
  return c;
}

int main() {
  // Every screen a settings row opens, plus settings itself (a row that
  // could not open its screen).
  const AppMode children[] = {
      AppMode::Stats,           AppMode::LibraryPreload, AppMode::PrefsFont,
      AppMode::PrefsFontBold,   AppMode::PrefsFontItalic,
      AppMode::PrefsFontBoldItalic, AppMode::Bookmarks,  AppMode::Chapters,
      AppMode::BookInfo,        AppMode::Search,         AppMode::Prefs};
  for (AppMode child : children) {
    const SettingsController c = Open(child, false, 3, 5);
    test::ExpectEq("returns to the same page", c.prefs_general_page_, 3);
    test::ExpectEq("returns to the same row", c.app_.selected, 5);
  }
  for (AppMode outside :
       {AppMode::Browser, AppMode::Book, AppMode::ImageViewer}) {
    const SettingsController c = Open(outside, false, 3, 5);
    test::ExpectEq("fresh open starts at page 0", c.prefs_general_page_, 0);
    test::ExpectEq("fresh open keeps the row as before", c.app_.selected, 5);
  }
  g_book_pages = 2;
  SettingsController c = Open(AppMode::BookInfo, true, 2, 1);
  test::ExpectEq("a page the book does not have", c.prefs_general_page_, 0);
  c.rows = 3;
  c.app_.selected = 7;
  c.app_.mode = AppMode::Chapters;
  c.ShowSettingsView(true);
  test::ExpectEq("row clamped to the page", c.app_.selected, 2);
  puts("PASS: settings returns to the row its child screen was opened from");
}
