// Runs the real "reset settings": every setting must end as in a fresh Prefs,
// and the library must follow a changed view or order.
#include "library/browser_view_utils.h"
#include "reader/reader_control_scheme.h"
#include "reader/reader_layout_state.h"
#include "settings/prefs.h"
#include "settings/prefs_button_ids.h"
#include "test_assert.h"
#include <3ds.h>

struct Book {};

static int g_writes = 0;
void Prefs::RequestWrite() { ++g_writes; }
void Prefs::ClearPendingCurrentBookRestore() {}
Prefs::Prefs(App *_app) : app(_app) { Init(); }
Prefs::~Prefs() {}

class App {
public:
  struct Owner {
    Prefs *p = nullptr;
    Prefs *operator->() const { return p; }
    Prefs *get() const { return p; }
    explicit operator bool() const { return p != nullptr; }
  } prefs;
  reader::ReaderLayoutState reader_layout;
  struct Screen {
    int linespacing = 0;
    void SetPixelSize(int) {}
    int color = 0, dirtied = 0;
    void SetColorMode(int v) { color = v; }
    void SetTopScreenWideMode(bool) {}
    void MarkAllScreensDirty() { ++dirtied; }
  } screen, *ts = &screen;
  int colorMode = 0;
  bool reopen = true;
  Book book;
  Book *selected = &book;
  int book_index = 9, page_start = -1, resorts = 0, covers = 0;
  void SetColorMode(int mode);
  void SetOrientation(u8 v) { reader_layout.orientation = v; }
  void MarkBookLayoutDirty() {}
  void MarkPrefsDirty() {}
  void PrintStatus(const char *) {}
  Book *GetSelectedBook() const { return selected; }
  void SetSelectedBook(Book *book_) { selected = book_; }
  void SelectBookAndShowPage(Book *book_);
  int GetBookIndex(Book *) const { return book_index; }
  void SetBrowserPageStart(int v) { page_start = v; }
  void ReSortLibraryBooks() {
    ++resorts;
    book_index = 13; // the order changed, so the selection moved
  }
  void ResetBrowserMarquee() {}
  void MarkBrowserDirty() {}
  void LoadVisibleBrowserCoverCaches() { ++covers; }
};

static void ApplyScreenIdleSettings(const Prefs *) {}
static int g_skin_mode = 0;
static void UiButtonSkin_SetColorMode(int mode) { g_skin_mode = mode; }

struct SettingsController {
  App app_;
  void PrefsRefreshButton(int) {}
  void ResetToDefaults();
};

#include "prefs_reset_under_test.inc"

int main() {
  SettingsController c;
  Prefs prefs(&c.app_), fresh(&c.app_);
  c.app_.prefs.p = &prefs;
  prefs.swapshoulder = true;
  prefs.time24h = false;
  prefs.show_time_remaining = true;
  prefs.browser_view_mode = BROWSER_VIEW_LIST;
  prefs.fixed_layout_rtl = true;
  prefs.fixed_layout_wide_top_screen = true;
  prefs.circle_pad_page_turn = false;
  prefs.disable_ebook_images = true;
  prefs.control_scheme_portrait = 1;
  prefs.control_scheme_landscape = 1;
  prefs.dim_screens_min = 0;
  prefs.screens_off_min = 0;
  prefs.library_sort_mode = LIBRARY_SORT_AUTHOR;
  // Not settings: reset leaves them alone.
  prefs.last_seen_version = "4.0.0";
  prefs.font_dir_pref = "sdmc:/fonts";
  prefs.book_dir_pref = "sdmc:/books";
  c.app_.reader_layout.font_size = 20;
  c.app_.reader_layout.hyphenation = false;
  c.app_.reader_layout.orientation = orientation_utils::ORIENT_LANDSCAPE;

  c.app_.colorMode = c.app_.screen.color = g_skin_mode = 3;

  c.ResetToDefaults();

  test::ExpectEq("App colour mode", c.app_.colorMode, 0);
  test::ExpectEq("text colour mode", c.app_.screen.color, 0);
  test::ExpectEq("button skin", g_skin_mode, 0);
  test::ExpectTrue("screens redrawn", c.app_.screen.dirtied > 0);

#define CHECK_DEFAULT(field)                                                   \
  test::ExpectEq(#field, (int)prefs.field, (int)fresh.field)
  CHECK_DEFAULT(swapshoulder);
  CHECK_DEFAULT(time24h);
  CHECK_DEFAULT(show_time_remaining);
  CHECK_DEFAULT(browser_view_mode);
  CHECK_DEFAULT(fixed_layout_rtl);
  CHECK_DEFAULT(fixed_layout_wide_top_screen);
  CHECK_DEFAULT(circle_pad_page_turn);
  CHECK_DEFAULT(disable_ebook_images);
  CHECK_DEFAULT(control_scheme_portrait);
  CHECK_DEFAULT(control_scheme_landscape);
  CHECK_DEFAULT(dim_screens_min);
  CHECK_DEFAULT(screens_off_min);
  CHECK_DEFAULT(library_sort_mode);
  test::ExpectTrue("release notes stay seen", prefs.last_seen_version == "4.0.0");
  test::ExpectTrue("font folder kept", prefs.font_dir_pref == "sdmc:/fonts");
  test::ExpectTrue("book folder kept", prefs.book_dir_pref == "sdmc:/books");
  test::ExpectEq("font size", c.app_.reader_layout.font_size, 12);
  test::ExpectTrue("hyphenation", c.app_.reader_layout.hyphenation);
  test::ExpectEq("orientation", c.app_.reader_layout.orientation,
                 orientation_utils::ORIENT_TURNED_LEFT);

  test::ExpectEq("library sorted again", c.app_.resorts, 1);
  const int per_page = browser_view_utils::PageSize(BROWSER_VIEW_GALLERY);
  test::ExpectEq("page holds the selection", c.app_.page_start,
                 13 / per_page * per_page);
  test::ExpectEq("covers of that page loaded", c.app_.covers, 1);
  test::ExpectTrue("write requested", g_writes > 0);
  puts("PASS: reset settings restores every default");
}
