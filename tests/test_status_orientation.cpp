#include <3ds.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <list>
#include <ctime>
#include <memory>
#include <string>
#include <vector>
#include "app/app_mode.h"
#include "app/status_controller.h"
#include "app/status_layout_utils.h"
#include "shared/app_flow_utils.h"
#include "shared/orientation_utils.h"
#include "test_assert.h"

static const int TEXT_STYLE_BROWSER = 1;

#include "reader/back_stack.h"
#include "reader/reader_controls.h"
#include "reader/image_viewer_formats.h"
struct Page {
  enum { IMAGE = 1 };
  struct Selectable { int kind, href_id; };
  std::vector<Selectable> items;
  const std::vector<Selectable> &GetRenderedSelectables() const { return items; }
};

struct Book {
  bool fixed = false;
  reader::BackStack back;
  reader::BackStack &GetNavBackStack() { return back; }
  const reader::BackStack &GetNavBackStack() const { return back; }
  u8 orientation = orientation_utils::ORIENT_LANDSCAPE;
  Page page;
  std::list<unsigned short> bookmarks;
  std::list<unsigned short> &GetBookmarks() { return bookmarks; }
  bool IsPdf() const { return fixed; }
  bool IsCbz() const { return false; }
  bool IsFixedLayout() const { return fixed; }
  bool HasReadingPaceEstimate() const { return false; }
  int EstimateRemainingBookMinutes() const { return -1; }
  int EstimateRemainingChapterMinutes() const { return -1; }
  int GetPageCount() const { return 10; }
  int GetPosition() const { return 2; }
  const char *name = "a.epub";
  int focus = -1;
  const char *GetFileName() const { return name; }
  bool IsMobiFile() const { return false; }
  int GetFocusedInlineLinkIndex() const { return focus; }
  u8 GetOrientation() const { return orientation; }
  Page *GetPage() { return &page; }
};

struct Text {
  struct Printed { std::string value; u16 *screen; int x, y; };
  struct Cleared { u16 *screen; int x0, y0, x1, y1; };
  struct Margins { int left = 12, right = 12, bottom = 36; } margin;
  u16 left{}, right{};
  u16 *screentop = &left, *screenbottom = &right, *screen = screentop;
  u8 orientation = orientation_utils::ORIENT_LANDSCAPE;
  int style = 7, x = 0, y = 0;
  std::vector<Printed> printed;
  std::vector<Cleared> cleared;
  u8 GetOrientation() const { return orientation; }
  u16 *GetScreen() const { return screen; }
  void SetScreen(u16 *value) { screen = value; }
  int GetStyle() const { return style; }
  void SetStyle(int value) { style = value; }
  int GetHeight() const { return 12; }
  int GetPixelSize() const { return 12; }
  void SetPixelSize(int) {}
  int GetColorMode() const { return 0; }
  void SetColorMode(int) {}
  bool IsAutoWrapEnabled() const { return true; }
  void SetAutoWrapEnabled(bool) {}
  bool IsClipToContentEnabled() const { return false; }
  void SetClipToContentEnabled(bool) {}
  int LogicalWidth() const {
    return orientation_utils::IsLandscape(orientation)
        ? (screen == screentop ? 400 : 320) : 240;
  }
  int LogicalHeight() const {
    return orientation_utils::IsLandscape(orientation)
        ? 240 : (screen == screentop ? 400 : 320);
  }
  int GetStringWidth(const char *value, int) const { return std::strlen(value) * 6; }
  u16 GetFgColor() const { return 0; }
  void SetPen(int px, int py) { x = px; y = py; }
  void PrintString(const char *value) {
    printed.push_back(Printed{value, screen, x, y});
  }
  void ClearRect(int x0, int y0, int x1, int y1) {
    cleared.push_back(Cleared{screen, x0, y0, x1, y1});
  }
  int bar_width = 0;
  void DrawRect(int x0, int, int x1, int, u16) { bar_width = x1 - x0; }
  void FillRect(int, int, int, int, u16) {}
};

struct Prefs { bool show_time_remaining = false, time24h = true; };
struct App {
  std::unique_ptr<Text> ts{new Text};
  Prefs settings;
  Prefs *prefs = &settings;
  Book *book = nullptr;
  AppMode mode = AppMode::Opening;
  AppMode GetMode() const { return mode; }
  Book *GetCurrentBook() const { return book; }
  bool link_focus = false;
  bool IsInlineLinkFocusActive() const { return link_focus; }
};

long long dslibris_test_clock = 1000;
long long dslibris_test_clock_step = 0;
static int battery_reads = 0;
static bool battery_available = false;
namespace battery_utils {
bool ReadBatteryState(u8 *percent, bool *charging, bool *approx) {
  ++battery_reads;
  *percent = 42; *charging = false; *approx = false;
  return battery_available;
}
void FormatBatteryString(char *out, size_t size, u8 percent, bool, bool) {
  std::snprintf(out, size, "%u%%", percent);
}
}

static const char *kOpeningStatusLabel = "opening";
#include "ui/scoped_text_state.h"
#include "status_orientation_under_test.inc"
namespace app_flow_utils {
#include "status_snapshot_under_test.inc"
}

static void CheckOpening(u8 orientation) {
  App app;
  auto &text = *app.ts;
  text.orientation = orientation;
  StatusController status(app);
  status.UpdateStatus();
  const bool landscape = orientation_utils::IsLandscape(orientation);
  const int width = landscape ? 320 : 240;
  const int height = landscape ? 240 : 400;
  u16 *expected_screen = landscape ? text.screenbottom : text.screentop;
  test::ExpectEq("opening draws one HUD strip", text.cleared.size(), 1);
  for (const auto &rect : text.cleared) {
    test::ExpectTrue("opening HUD uses the active screen", rect.screen == expected_screen);
    test::ExpectTrue("opening HUD clearing stays within logical screen",
                     rect.x0 >= 0 && rect.y0 >= 0 && rect.x1 <= width && rect.y1 <= height);
  }
  test::ExpectEq("opening prints clock and state", text.printed.size(), 2);
  bool found_opening = false;
  for (const auto &line : text.printed) {
    test::ExpectTrue("opening text uses the active screen", line.screen == expected_screen);
    test::ExpectTrue("opening text is visible within logical screen",
                     line.x >= 0 && line.x + (int)line.value.size() * 6 <= width &&
                         line.y - text.GetHeight() >= 0 && line.y <= height);
    found_opening |= line.value == "opening";
  }
  test::ExpectTrue("opening state remains visible without current book", found_opening);
  test::ExpectTrue("HUD restores screen", text.screen == text.screentop);
  test::ExpectEq("HUD restores style", text.style, 7);
  test::ExpectEq("HUD restores margin", text.margin.bottom, 36);
}

static void CheckBatteryRefreshBudget() {
  App app;
  Book book;
  app.book = &book;
  app.mode = AppMode::Book;
  app.ts->orientation = orientation_utils::ORIENT_TURNED_RIGHT;
  StatusController status(app);
  battery_reads = 0;
  battery_available = true;
  status.UpdateStatus();
  for (int i = 0; i < 20; ++i) {
    dslibris_test_clock += 100;
    status.RequestStatusRedraw();
    status.UpdateStatus();
  }
  test::ExpectEq("forced HUD redraws reuse the battery sample", battery_reads, 1);
  int displayed = 0;
  for (const auto &line : app.ts->printed) displayed += line.value == "42%";
  test::ExpectEq("battery stays visible on every redraw", displayed, 21);
  dslibris_test_clock += 30000;
  battery_available = false;
  status.RequestStatusRedraw(); status.UpdateStatus();
  test::ExpectEq("battery refreshes after its interval", battery_reads, 2);
  status.RequestStatusRedraw(); status.UpdateStatus();
  test::ExpectEq("unavailable service is not retried every page", battery_reads, 2);
  dslibris_test_clock += 30000;
  battery_available = true;
  status.RequestStatusRedraw(); status.UpdateStatus();
  test::ExpectEq("battery service is retried after its interval", battery_reads, 3);
  battery_available = false;
}

// After a link jump the hint names only the way back, so the progress bar keeps
// a readable width.
static void CheckBackHintLeavesRoomForProgress() {
  App app;
  Book book;
  app.book = &book;
  app.mode = AppMode::Book;
  app.ts->orientation = orientation_utils::ORIENT_TURNED_LEFT;
  battery_available = true;
  StatusController status(app);
  status.UpdateStatus();
  const int normal = app.ts->bar_width;
  test::ExpectTrue("portrait HUD draws a progress bar", normal > 0);
  book.back.Push(1);
  app.ts->printed.clear();
  app.ts->bar_width = 0;
  status.RequestStatusRedraw();
  status.UpdateStatus();
  bool back = false;
  for (const auto &line : app.ts->printed) back |= line.value == "X:back";
  test::ExpectTrue("portrait HUD names the way back", back);
  test::ExpectTrue("way back does not shrink the bar", app.ts->bar_width >= normal);
  battery_available = false;
}

// "A:image" is offered only where the viewer opens, in both HUD layouts.
static void CheckImageHint() {
  struct Case { const char *name; int link; const char *want; };
  const Case cases[] = {{"a.docx", 0, "A:image"}, {"a.epub", 1, "A:image X:link"},
                        {"a.odt", 0, nullptr}, {"a.odt", 1, "X:link"}};
  for (u8 orientation : {(u8)orientation_utils::ORIENT_LANDSCAPE,
                         (u8)orientation_utils::ORIENT_TURNED_LEFT}) {
    for (const Case &c : cases) {
      App app;
      Book book;
      book.name = c.name;
      book.focus = 0;
      book.page.items = {{Page::IMAGE, c.link}};
      app.book = &book;
      app.mode = AppMode::Book;
      app.link_focus = true;
      app.ts->orientation = orientation;
      StatusController status(app);
      status.UpdateStatus();
      std::string shown;
      for (const auto &line : app.ts->printed)
        if (line.value.find(':') != std::string::npos &&
            line.value.find_first_of("AX") == 0)
          shown = line.value;
      test::ExpectStrEq(c.name, shown.c_str(), c.want ? c.want : "");
    }
  }
}

int main() {
  CheckImageHint();
  CheckBackHintLeavesRoomForProgress();
  CheckOpening(orientation_utils::ORIENT_LANDSCAPE);
  CheckOpening(orientation_utils::ORIENT_TURNED_LEFT);
  CheckOpening(orientation_utils::ORIENT_TURNED_RIGHT);
  App app;
  Book fixed;
  fixed.fixed = true;
  app.book = &fixed;
  app.mode = AppMode::Book;
  StatusController status(app);
  status.UpdateStatus();
  test::ExpectEq("fixed-layout book retains clock and page HUD", app.ts->cleared.size(), 2);
  test::ExpectStrEq("fixed-layout book retains page counter",
                     app.ts->printed.back().value.c_str(), "3/10");
  {
    App reflow_app;
    Book reflow;
    reflow.fixed = false;
    reflow_app.book = &reflow;
    reflow_app.mode = AppMode::Book;
    StatusController hud(reflow_app);
    hud.UpdateStatus();
    test::ExpectStrEq("landscape reflow HUD without bookmark",
                      reflow_app.ts->printed.back().value.c_str(), "3/10");
    reflow.bookmarks.push_back(2);
    hud.RequestStatusRedraw();
    hud.UpdateStatus();
    test::ExpectStrEq("landscape reflow HUD marks bookmark",
                      reflow_app.ts->printed.back().value.c_str(), "3/10*");
  }
  CheckBatteryRefreshBudget();
  return 0;
}
