// Runs the real X handling of the library and the reader: the new colour mode
// must be queued for saving, as when it is changed in settings.
#include "settings/color_mode_cycle.h"
#include "test_assert.h"
#include <3ds.h>

static int g_skin_mode = 0;
void UiButtonSkin_SetColorMode(int mode) { g_skin_mode = mode; }

struct Text {
  int color = 0;
  int GetColorMode() const { return color; }
  void SetColorMode(int v) { color = v; }
  int dirtied = 0;
  void MarkAllScreensDirty() { ++dirtied; }
};
struct Prefs {
  int requested = 0;
  void RequestWrite() { ++requested; }
};
struct App {
  struct Keys {
    u32 x = 1;
  } key;
  struct Owner {
    Prefs value;
    Prefs *operator->() { return &value; }
    Prefs *get() { return &value; }
    explicit operator bool() const { return true; }
  } prefs;
  Text text;
  struct TextOwner {
    Text *p;
    Text *get() { return p; }
    Text *operator->() { return p; }
    explicit operator bool() const { return p != nullptr; }
  } ts{&text};
  u8 colorMode = 0;
  void SetColorMode(int mode);
  void SetBrowserDirty(bool) {}
};

#include "set_color_mode.inc"

struct Marquee {
  void Reset() {}
} g_marquee;
struct Book {};
namespace book_nav {
void DrawPage(Book *, Text *) {}
} // namespace book_nav

static void LibraryKey(App &app_, u32 keys) {
#include "library_color_key.inc"
}

static void ReaderKey(App &app, u32 keys) {
  struct {
    u32 color_cycle = 1;
  } ctrl;
  Text *ts = app.ts.get();
  Book *book = nullptr;
  bool status_dirty = false;
#include "reader_color_key.inc"
  (void)status_dirty;
}

int main() {
  App app;
  LibraryKey(app, app.key.x);
  test::ExpectEq("library changes colour", app.text.color, 1);
  test::ExpectEq("library keeps App in step", app.colorMode, 1);
  test::ExpectEq("library queues the write", app.prefs.value.requested, 1);
  test::ExpectEq("library changes the buttons", g_skin_mode, 1);
  test::ExpectEq("library redraws", app.text.dirtied, 1);
  ReaderKey(app, 1);
  test::ExpectEq("reader changes colour", app.text.color, 2);
  test::ExpectEq("reader keeps App in step", app.colorMode, 2);
  test::ExpectEq("reader queues the write", app.prefs.value.requested, 2);
  test::ExpectEq("reader changes the buttons", g_skin_mode, 2);
  test::ExpectEq("reader redraws", app.text.dirtied, 2);
  puts("PASS: the colour key saves the choice");
}
