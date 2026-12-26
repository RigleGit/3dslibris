#include "ui/notice_popup.h"
#include "ui/notice_queue.h"
#include "app/version.h"
#include "shared/orientation_utils.h"
#include "shared/screen_dimensions.h"

#include <3ds.h>

#include "test_assert.h"
#include "ui/text.h"
#include <algorithm>

using namespace notice_popup;

static int Measure(const char *text, void *) { return (int)strlen(text) * 6; }

static void TestWrapNewlinesAndWidth() {
  std::vector<std::string> l = Wrap("ab cd\n\nef", 18, Measure, nullptr);
  test::ExpectEq("count", (int)l.size(), 4);
  test::ExpectStrEq("l0", l[0].c_str(), "ab");
  test::ExpectStrEq("l1", l[1].c_str(), "cd");
  test::ExpectStrEq("l2", l[2].c_str(), "");
  test::ExpectStrEq("l3", l[3].c_str(), "ef");
}

static void TestWrapLongWord() {
  std::vector<std::string> l = Wrap("a abcdefghij b", 18, Measure, nullptr);
  test::ExpectEq("count", (int)l.size(), 3);
  test::ExpectStrEq("l0", l[0].c_str(), "a");
  test::ExpectStrEq("l1", l[1].c_str(), "abcdefghij");
  test::ExpectStrEq("l2", l[2].c_str(), "b");
}

static void TestScrollClamps() {
  Scroll s;
  s.Reset(12, 8);
  test::ExpectFalse("up at top", s.CanUp());
  test::ExpectTrue("down", s.CanDown());
  test::ExpectTrue("changed", s.By(10));
  test::ExpectEq("first", s.first, 4);
  test::ExpectFalse("down at end", s.CanDown());
  test::ExpectFalse("no change", s.By(1));
  test::ExpectTrue("up", s.By(-100));
  test::ExpectEq("first0", s.first, 0);
}

static void TestScrollNoopWhenFits() {
  Scroll s;
  s.Reset(5, 8);
  test::ExpectFalse("by", s.By(3));
  test::ExpectFalse("down", s.CanDown());
  test::ExpectFalse("up", s.CanUp());
  test::ExpectEq("first", s.first, 0);
}

static void TestDpadAndCpad() {
  Scroll s;
  TouchState t;
  s.Reset(12, 8);
  FrameInput in;
  in.keys_down = KEY_DDOWN;
  test::ExpectEq("ddown", HandleInput(in, &s, &t, 10), kScrolled);
  test::ExpectEq("first1", s.first, 1);
  in.keys_down = KEY_CPAD_DOWN;
  HandleInput(in, &s, &t, 10);
  test::ExpectEq("first2", s.first, 2);
  in.keys_down = KEY_DUP;
  HandleInput(in, &s, &t, 10);
  in.keys_down = KEY_CPAD_UP;
  HandleInput(in, &s, &t, 10);
  test::ExpectEq("first0", s.first, 0);
  test::ExpectEq("none", HandleInput(in, &s, &t, 10), kNone);
}

static void TestAAndBClose() {
  Scroll s;
  TouchState t;
  s.Reset(3, 8);
  FrameInput in;
  in.keys_down = KEY_A;
  test::ExpectEq("a", HandleInput(in, &s, &t, 10), kClose);
  in.keys_down = KEY_B;
  test::ExpectEq("b", HandleInput(in, &s, &t, 10), kClose);
}

static void TestDragScrollsTapCloses() {
  Scroll s;
  TouchState t;
  s.Reset(20, 8);
  const int lh = 10;
  FrameInput in;
  in.touch_active = true;
  in.touch_raw_y = 200;
  test::ExpectEq("press", HandleInput(in, &s, &t, lh), kNone);
  Action last = kNone;
  for (int y = 190; y >= 170; y -= 5) {
    in.touch_raw_y = y;
    Action a = HandleInput(in, &s, &t, lh);
    if (a == kScrolled) last = a;
  }
  test::ExpectEq("scrolled", last, kScrolled);
  in.touch_active = false;
  test::ExpectEq("release", HandleInput(in, &s, &t, lh), kNone);
  test::ExpectEq("first", s.first, 3);

  TouchState t2;
  in.touch_active = true;
  in.touch_raw_y = 100;
  HandleInput(in, &s, &t2, lh);
  in.touch_active = false;
  test::ExpectEq("tap closes", HandleInput(in, &s, &t2, lh), kClose);
}

static bool Printed(const Text &t, const std::string &v) {
  return std::find(t.printed_strings.begin(), t.printed_strings.end(), v) !=
         t.printed_strings.end();
}

static void TestDrawPrintsVisibleWindowAndFooter() {
  Text ts;
  ts.capture_rendered_text = true;
  u16 buf[1];
  ts.screenbottom = buf;
  std::vector<std::string> lines;
  for (int i = 0; i < 14; ++i)
    lines.push_back("line" + std::to_string(i));
  Scroll s;
  s.Reset(14, kMaxVisibleRows);
  s.By(2);
  Draw(&ts, lines, s);
  test::ExpectFalse("line0 hidden", Printed(ts, "line0"));
  test::ExpectFalse("line1 hidden", Printed(ts, "line1"));
  test::ExpectTrue("line2 shown", Printed(ts, "line2"));
  test::ExpectTrue("line12 shown", Printed(ts, "line12"));
  test::ExpectFalse("line13 hidden", Printed(ts, "line13"));
  test::ExpectTrue("footer", Printed(ts, "Tap or press A to close"));
}

static void TestQueueSdBeforeNotes() {
  sd_space_monitor::Get() = sd_space_monitor::State();
  notice_queue::SetReleaseNotesPending(true);
  sd_space_monitor::Get().pending = true;
  sd_space_monitor::Get().message = "sd low";
  std::string text;
  test::ExpectEq("sd first", (int)notice_queue::Current(&text),
                 (int)notice_queue::kSdSpace);
  test::ExpectTrue("sd text", text == "sd low");
  test::ExpectTrue("has pending", notice_queue::HasPending());
  test::ExpectEq("dismiss sd", (int)notice_queue::DismissCurrent(),
                 (int)notice_queue::kSdSpace);
  test::ExpectEq("notes next", (int)notice_queue::Current(&text),
                 (int)notice_queue::kReleaseNotes);
  test::ExpectTrue("notes text", text == RELEASE_NOTES_SHORT);
  test::ExpectEq("dismiss notes", (int)notice_queue::DismissCurrent(),
                 (int)notice_queue::kReleaseNotes);
  test::ExpectFalse("none left", notice_queue::HasPending());
  test::ExpectEq("empty", (int)notice_queue::Current(NULL),
                 (int)notice_queue::kNone);
}

static void TestNotesShownWhenAbsentOrOlder() {
  test::ExpectTrue("empty", notice_queue::ShouldShowReleaseNotes("", "4.1.0"));
  test::ExpectTrue("older",
                   notice_queue::ShouldShowReleaseNotes("4.0.1", "4.1.0"));
  test::ExpectFalse("same",
                    notice_queue::ShouldShowReleaseNotes("4.1.0", "4.1.0"));
}

static void TestLineHeightMatchesDrawPitch() {
  Text ts;
  ts.SetPixelSize(20);
  test::ExpectEq("pitch", notice_popup::LineHeight(&ts), 11 + 2);
}

static void TestMaxVisibleRows() {
  test::ExpectEq("rows", kMaxVisibleRows, 11);
}

static void TestReleaseNotesFitWithoutScrolling() {
  // Approximate the 11 px browser font at ~6 px per byte, wrapped to the
  // width LibraryController::EnsureNoticeWrapped uses.
  std::vector<std::string> l = Wrap(
      RELEASE_NOTES_SHORT, screen_dims::kBottomScreenWidthPx - 24 - 12 - 24,
      Measure, nullptr);
  test::ExpectTrue("fits", (int)l.size() <= kMaxVisibleRows);
}

static void TestDrawClampsWideBoxToScreen() {
  Text ts;
  ts.capture_rendered_text = true;
  ts.string_advance_per_byte = 6;
  u16 buf[1];
  ts.screenbottom = buf;
  std::vector<std::string> lines;
  lines.push_back(std::string(120, 'W')); // 720 px, unbreakable
  Scroll s;
  s.Reset(1, kMaxVisibleRows);
  Draw(&ts, lines, s);
  test::ExpectTrue("box drawn", !ts.filled_rects.empty());
  const Text::FilledRect &r = ts.filled_rects.front();
  test::ExpectTrue("x0 on screen", r.x0 >= 0);
  test::ExpectTrue("x1 on screen",
                   r.x1 <= screen_dims::kBottomScreenWidthPx - 1);
  test::ExpectTrue("x0 < x1", r.x0 < r.x1);
}

// Drives a full press-drag-release through the logical mapping. The library
// is drawn turned, so a logical vertical drag moves along raw x.
static Action DragLogicalUp(unsigned char orientation, Scroll *s) {
  TouchState t;
  const int lh = 10;
  Action last = kNone;
  for (int step = 0; step <= 6; ++step) {
    // Logical y goes 200 -> 140 (finger moves up the logical page).
    const int ly = 200 - step * 10, lx = 120;
    int raw_x, raw_y;
    if (orientation_utils::IsTurnedRight(orientation)) {
      raw_x = ly;          // logical y = raw_x
      raw_y = 239 - lx;    // logical x = 239 - raw_y
    } else {
      raw_x = 319 - ly;    // logical y = 319 - raw_x
      raw_y = lx;          // logical x = raw_y
    }
    FrameInput raw(0, 0, true, raw_x, raw_y, 0);
    Action a = HandleInput(ToLogicalInput(raw, orientation), s, &t, lh);
    if (a == kClose) return kClose;
    if (a == kScrolled) last = a;
  }
  FrameInput up;
  Action a = HandleInput(ToLogicalInput(up, orientation), s, &t, lh);
  return a == kClose ? kClose : last;
}

static void TestTurnedDragScrollsAndDoesNotClose() {
  const unsigned char orients[] = {orientation_utils::ORIENT_TURNED_LEFT,
                                   orientation_utils::ORIENT_TURNED_RIGHT};
  for (unsigned char o : orients) {
    Scroll s;
    s.Reset(30, kMaxVisibleRows);
    test::ExpectEq("drag scrolls", DragLogicalUp(o, &s), kScrolled);
    test::ExpectTrue("moved down", s.first > 0);
  }
}

static void TestTurnedTouchUsesLogicalY() {
  FrameInput raw(0, 0, true, 100, 30, 0);
  FrameInput l = ToLogicalInput(raw, orientation_utils::ORIENT_TURNED_LEFT);
  test::ExpectEq("tl x", l.touch_raw_x, 30);
  test::ExpectEq("tl y", l.touch_raw_y, 219);
  l = ToLogicalInput(raw, orientation_utils::ORIENT_TURNED_RIGHT);
  test::ExpectEq("tr x", l.touch_raw_x, 209);
  test::ExpectEq("tr y", l.touch_raw_y, 100);
  l = ToLogicalInput(raw, orientation_utils::ORIENT_LANDSCAPE);
  test::ExpectEq("ls x", l.touch_raw_x, 100);
  test::ExpectEq("ls y", l.touch_raw_y, 30);
}

static void TestTurnedDpadMatchesGridNav() {
  // Same rotation as LibraryController's map_grid_nav.
  const unsigned char tl = orientation_utils::ORIENT_TURNED_LEFT;
  const unsigned char tr = orientation_utils::ORIENT_TURNED_RIGHT;
  const unsigned char ls = orientation_utils::ORIENT_LANDSCAPE;
  FrameInput in;
  in.keys_down = KEY_DRIGHT;
  test::ExpectEqU("tl right=up", ToLogicalInput(in, tl).keys_down, KEY_DUP);
  in.keys_down = KEY_DLEFT;
  test::ExpectEqU("tl left=down", ToLogicalInput(in, tl).keys_down, KEY_DDOWN);
  in.keys_down = KEY_DDOWN;
  test::ExpectEqU("tl down=right", ToLogicalInput(in, tl).keys_down,
                  KEY_DRIGHT);
  in.keys_down = KEY_CPAD_RIGHT;
  test::ExpectEqU("tl cpad right=up", ToLogicalInput(in, tl).keys_down,
                  KEY_CPAD_UP);
  in.keys_down = KEY_DLEFT;
  test::ExpectEqU("tr left=up", ToLogicalInput(in, tr).keys_down, KEY_DUP);
  in.keys_down = KEY_DRIGHT;
  test::ExpectEqU("tr right=down", ToLogicalInput(in, tr).keys_down,
                  KEY_DDOWN);
  in.keys_down = KEY_CPAD_LEFT;
  test::ExpectEqU("tr cpad left=up", ToLogicalInput(in, tr).keys_down,
                  KEY_CPAD_UP);
  in.keys_down = KEY_DDOWN | KEY_A;
  test::ExpectEqU("ls identity", ToLogicalInput(in, ls).keys_down,
                  KEY_DDOWN | KEY_A);
  in.keys_down = KEY_A | KEY_B;
  test::ExpectEqU("tl keeps A/B", ToLogicalInput(in, tl).keys_down,
                  KEY_A | KEY_B);

  // Turned left: physical D-pad left is logical down, so it scrolls.
  Scroll s;
  TouchState t;
  s.Reset(30, kMaxVisibleRows);
  in.keys_down = KEY_DLEFT;
  test::ExpectEq("tl left scrolls", HandleInput(ToLogicalInput(in, tl), &s,
                                                &t, 10), kScrolled);
  test::ExpectEq("first1", s.first, 1);
}

int main() {
  TestQueueSdBeforeNotes();
  TestNotesShownWhenAbsentOrOlder();
  TestLineHeightMatchesDrawPitch();
  TestDrawPrintsVisibleWindowAndFooter();
  TestWrapNewlinesAndWidth();
  TestWrapLongWord();
  TestScrollClamps();
  TestScrollNoopWhenFits();
  TestDpadAndCpad();
  TestAAndBClose();
  TestDragScrollsTapCloses();
  TestMaxVisibleRows();
  TestReleaseNotesFitWithoutScrolling();
  TestDrawClampsWideBoxToScreen();
  TestTurnedDragScrollsAndDoesNotClose();
  TestTurnedTouchUsesLogicalY();
  TestTurnedDpadMatchesGridNav();
  printf("test_notice_popup: OK\n");
  return 0;
}
