#include "ui/notice_popup.h"
#include "ui/notice_queue.h"
#include "app/version.h"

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
  ts.screenright = buf;
  std::vector<std::string> lines;
  for (int i = 0; i < 12; ++i)
    lines.push_back("line" + std::to_string(i));
  Scroll s;
  s.Reset(12, kMaxVisibleRows);
  s.By(2);
  Draw(&ts, lines, s);
  test::ExpectFalse("line0 hidden", Printed(ts, "line0"));
  test::ExpectFalse("line1 hidden", Printed(ts, "line1"));
  test::ExpectTrue("line2 shown", Printed(ts, "line2"));
  test::ExpectTrue("line10 shown", Printed(ts, "line10"));
  test::ExpectFalse("line11 hidden", Printed(ts, "line11"));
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
  printf("test_notice_popup: OK\n");
  return 0;
}
