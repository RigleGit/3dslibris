// The footer buttons are shared by several screens: whatever was on screen
// before, each one must show the icon of its own label.
#include <cctype>
#include <cstdio>
#include <cstring>
#include <vector>

#include "ui/button.h"
#include "ui/screen_layout_constants.h"

// The skin only records which icon the real Button resolved.
static UiButtonIconId drawn_icon;
bool UiButtonSkin_Init() { return true; }
void UiButtonSkin_Draw(u16 *, int, int, int, int, int, int, int,
                       UiButtonSkinState, bool) {}
void UiButtonSkin_DrawIcon(u16 *, int, int, int, int, int, int, int,
                           UiButtonIconId id, bool) {
  drawn_icon = id;
}
int UiButtonSkin_IconBlockWidth(int height) { return height; }

struct App {
  Button buttonprev, buttonnext, buttonprefs, buttonback;
  bool in_folder = false;
  bool IsBrowserInsideFolder() const { return in_folder; }
};
struct LibraryController {
  App &app_;
  void LayoutBrowserNavButtons();
};
struct PagedListMenu {
  Button *buttonprev, *buttonnext, *buttonprefs;
  void LayoutFooterButtons();
};
static const int LIST_FOOTER_Y = 292;
static const int PREFS_LIBRARY_BTN_X = 130, PREFS_LIBRARY_BTN_Y = 286;
static const int PREFS_LIBRARY_BTN_W = 104, PREFS_LIBRARY_BTN_H = 26;
#include "footer_under_test.inc"

static int failures = 0;
static const char *view = "";
static const char *before = "";

static void Expect(Button &button, UiButtonIconId want) {
  drawn_icon = UI_BUTTON_ICON_NONE;
  button.Draw(false);
  if (drawn_icon != want) {
    std::fprintf(stderr, "%s after %s: \"%s\" has icon %d, not %d\n", view,
                 before, button.GetLabel(), (int)drawn_icon, (int)want);
    ++failures;
  }
}

int main() {
  Text ts;
  std::vector<u16> pixels(400 * 400);
  ts.screen = ts.screenbottom = pixels.data();
  App app;
  for (Button *b : {&app.buttonprev, &app.buttonnext, &app.buttonprefs,
                    &app.buttonback})
    b->Init(&ts);
  LibraryController library{app};
  PagedListMenu list{&app.buttonprev, &app.buttonnext, &app.buttonprefs};

  // Each view in turn, coming from the library root (icons) and from a folder
  // (no icons).
  for (bool folder : {false, true}) {
    before = folder ? "a folder" : "the library root";
    const auto visit_library = [&](bool in_folder) {
      app.in_folder = in_folder;
      library.LayoutBrowserNavButtons();
    };
    const auto library_icons = [&]() {
      const bool in = app.in_folder;
      view = in ? "folder" : "library root";
      Expect(app.buttonprev, in ? UI_BUTTON_ICON_NONE : UI_BUTTON_ICON_PREV);
      Expect(app.buttonnext, in ? UI_BUTTON_ICON_NONE : UI_BUTTON_ICON_NEXT);
      Expect(app.buttonprefs, in ? UI_BUTTON_ICON_NONE : UI_BUTTON_ICON_GEAR);
      if (in)
        Expect(app.buttonback, UI_BUTTON_ICON_NONE);
    };
    const auto nav_icons = [&](Button &middle, UiButtonIconId icon) {
      Expect(app.buttonprev, UI_BUTTON_ICON_PREV);
      Expect(app.buttonnext, UI_BUTTON_ICON_NEXT);
      Expect(middle, icon);
    };

    visit_library(folder);
    library_icons();

    visit_library(folder);
    view = "list";
    list.LayoutFooterButtons();
    nav_icons(app.buttonprefs, UI_BUTTON_ICON_BACK);

    visit_library(folder);
    view = "font";
    LayoutFooterButtons(&app.buttonprev, &app.buttonnext, &app.buttonprefs);
    nav_icons(app.buttonprefs, UI_BUTTON_ICON_BACK);

    visit_library(folder);
    view = "library settings";
    SyncLibraryButtonLayout(&app.buttonprefs, true, false);
    Expect(app.buttonprefs, UI_BUTTON_ICON_HOME);

    visit_library(folder);
    view = "book settings";
    SyncLibraryButtonLayout(&app.buttonprefs, false, true);
    Expect(app.buttonprefs, UI_BUTTON_ICON_BACK);

    visit_library(folder);
    view = "book info";
    LayoutBookInfoFooter(&app.buttonprev, &app.buttonback, &app.buttonnext);
    nav_icons(app.buttonback, UI_BUTTON_ICON_BACK);

    // And back to the library, root and folder, from that view.
    before = "book info";
    visit_library(false);
    library_icons();
    visit_library(true);
    library_icons();
  }
  if (!failures)
    std::puts("PASS: every screen places its own footer buttons");
  return failures ? 1 : 0;
}
