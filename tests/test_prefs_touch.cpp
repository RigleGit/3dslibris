// Runs the real settings touch dispatch against the real row geometry: what is
// under the finger must win over a neighbour that is only within the slack.
#include "app/app_mode.h"
#include "app/frame_input.h"
#include "settings/prefs_button_context_utils.h"
#include "settings/prefs_button_ids.h"
#include "test_assert.h"
#include "ui/screen_layout_constants.h"
#include "ui/touch_utils.h"
#include <3ds.h>
#include <vector>

Button::Button() : origin(), extent() {}
void Button::PlaceInFooter(u16 x, u16 y, u16 w, u16 h, const char *, bool) {
  Move(x, y);
  Resize(w, h);
}

static const u32 KEY_TOUCH = 1;
static const int PREFS_LIBRARY_BTN_X = 130, PREFS_LIBRARY_BTN_Y = 286;
static const int PREFS_LIBRARY_BTN_W = 104, PREFS_LIBRARY_BTN_H = 26;
static const int PREFS_ROW_X = 5, PREFS_ROW_W = 230;

static const int kNoRow = -1;
static bool g_book_context = false;

struct App {
  Button buttonprefs;
  Button prefsButtons[PREFS_BUTTON_COUNT];
  int selected = 0;
  int returned = 0, library = 0;
  touchPosition point = {0, 0};
  bool IsBookSettingsContext() const { return g_book_context; }
  void *GetCurrentBook() const { return nullptr; }
  touchPosition MapTouch(const FrameInput &) const { return point; }
  AppMode GetMode() const { return AppMode::Prefs; }
  void ReturnFromPrefs() { ++returned; }
  void ShowLibraryView() { ++library; }
  int GetPrefsSelectedIndex() const { return selected; }
  void SetPrefsSelectedIndex(int value) { selected = value; }
  bool IsPrefsDirty() const { return false; }
};

static bool CurrentBookHasExtraPrefsPage(void *, bool) { return true; }
static int CurrentBookPrefsPageCount(void *, bool) { return 3; }

struct SettingsController {
  App app_;
  int prefs_general_page_ = 3;
  u8 rows = 8;
  int pressed = kNoRow, paged_to = -1;
  Button button_prefs_page_nav_, button_prefs_page_next_, button_prefs_library_;
  u8 PrefsVisibleButtonCount() const { return rows; }
  // Actions without a left/right value, one per row.
  int EffectiveButtonForSlot(int slot) const { return slot; }
  void PrefsHandlePress() { pressed = app_.selected; }
  void GoToPrefsPage(int page) { paged_to = page; }
  void PrefsDraw() {}
  void PrefsIncreasePixelSize() { pressed = app_.selected; }
  void PrefsDecreasePixelSize() { pressed = app_.selected; }
  void PrefsIncreaseLineSpacing() { pressed = app_.selected; }
  void PrefsDecreaseLineSpacing() { pressed = app_.selected; }
  void PrefsIncreaseParaspacing() { pressed = app_.selected; }
  void PrefsDecreaseParaspacing() { pressed = app_.selected; }
  void PrefsHandleTouch(const FrameInput &input);
};

#include "prefs_touch_under_test.inc"

// Same geometry PrefsDraw and PrefsInit give the controls.
static void Layout(SettingsController &c) {
  const int pitch = settings::PrefsRowPitch(c.rows);
  for (int slot = 0; slot < c.rows; ++slot) {
    Button &row = c.app_.prefsButtons[settings::PrefsButtonIndexForAction(slot)];
    row.Resize(230, pitch - 2);
    row.Move(5, slot * pitch);
  }
  c.button_prefs_page_nav_.Resize(screen_layout::kFooterNavW,
                                  screen_layout::kFooterButtonH);
  c.button_prefs_page_nav_.Move(screen_layout::kFooterRightX,
                                screen_layout::kFooterY);
  c.button_prefs_page_next_ = c.button_prefs_page_nav_;
}

static SettingsController Touch(u8 rows, int x, int y) {
  SettingsController c;
  c.rows = rows;
  Layout(c);
  c.app_.point.px = (u16)x;
  c.app_.point.py = (u16)y;
  c.PrefsHandleTouch(FrameInput(KEY_TOUCH, 0, true, 0, 0, 0));
  return c;
}

int main() {
  for (u8 rows = 5; rows <= 8; ++rows) {
    const int pitch = settings::PrefsRowPitch(rows);
    for (int slot = 0; slot < rows; ++slot) {
      // Every pixel inside a row (EnclosesPoint excludes the border).
      for (int y = slot * pitch + 1; y < slot * pitch + pitch - 2; ++y) {
        const SettingsController c = Touch(rows, 120, y);
        test::ExpectEq("the row under the finger is pressed", c.pressed, slot);
      }
    }
    // Between two rows the nearest one still answers.
    test::ExpectEq("just below a row", Touch(rows, 120, pitch - 2).pressed, 0);
    test::ExpectEq("just above the next row", Touch(rows, 120, pitch).pressed, 1);
  }

  // Library page 3: "back" sits at the left of the footer.
  SettingsController footer = Touch(8, 30, 305);
  test::ExpectEq("footer button under the finger", footer.paged_to, 2);
  test::ExpectEq("footer touch presses no row", footer.pressed, kNoRow);
  footer = Touch(8, 120, 305);
  test::ExpectEq("middle footer button returns", footer.app_.returned, 1);
  footer = Touch(8, 30, 292);
  test::ExpectEq("slack above the footer", footer.paged_to, 2);

  // A footer button within the slack must not take a touch on a row.
  g_book_context = true;
  footer = Touch(9, 200, 9 * settings::PrefsRowPitch(9) - 3);
  test::ExpectEq("row wins over the footer slack", footer.pressed, 8);
  test::ExpectEq("and the page does not turn", footer.paged_to, -1);
  puts("PASS: settings touch prefers what is under the finger");
}
