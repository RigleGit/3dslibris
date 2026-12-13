#include "app/screen_idle_controller.h"

#include <string>

#include "test_assert.h"

using namespace screen_idle;

namespace {
const uint64_t kMin = 60000;

struct Fake {
  uint32_t bright[3];
  bool get_ok;
  std::string log;
  Fake() : get_ok(true) { bright[0] = 0; bright[1] = 0x40; bright[2] = 0x50; }
};

bool Get(uint32_t s, uint32_t *raw, void *c) {
  Fake *f = (Fake *)c;
  if (!f->get_ok) return false;
  *raw = f->bright[s];
  return true;
}
bool Set(uint32_t s, uint32_t raw, void *c) {
  Fake *f = (Fake *)c;
  char b[48];
  snprintf(b, sizeof b, "B%u=%x;", s, raw);
  f->log += b;
  return true;
}
bool Light(uint32_t s, bool on, void *c) {
  Fake *f = (Fake *)c;
  char b[48];
  snprintf(b, sizeof b, "L%u=%d;", s, on ? 1 : 0);
  f->log += b;
  return true;
}
LcdOps Ops(Fake *f) {
  LcdOps o;
  o.get_brightness = Get;
  o.set_brightness = Set;
  o.set_backlight = Light;
  o.ctx = f;
  return o;
}
FrameInput At(uint64_t ms, uint32_t down = 0, uint32_t held = 0,
              bool touch = false) {
  return FrameInput(down, held, touch, 0, 0, ms);
}
bool Empty(const FrameInput &f) {
  return !f.keys_down && !f.keys_held && !f.touch_active;
}
}  // namespace

static void TestDimsAfterThreeMinutes() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin - 1));
  test::ExpectEq("active", c.state(), kActive);
  c.Filter(At(3 * kMin));
  test::ExpectEq("dimmed", c.state(), kDimmed);
  test::ExpectStrEq("log", f.log.c_str(),
                    ("B1=" + std::string("10") + ";B2=10;").c_str());
}

static void TestOffAfterTenMinutes() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  f.log.clear();
  c.Filter(At(10 * kMin));
  test::ExpectEq("off", c.state(), kOff);
  test::ExpectStrEq("log", f.log.c_str(), "L1=0;L2=0;");
}

static void TestActivityResetsTimer() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  FrameInput r = c.Filter(At(2 * kMin, 1));
  test::ExpectEqU("passes", r.keys_down, 1u);
  c.Filter(At(4 * kMin));
  test::ExpectEq("still active", c.state(), kActive);
  c.Filter(At(5 * kMin));
  test::ExpectEq("dim", c.state(), kDimmed);
}

static void TestWakeFromDimRestoresBrightness() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  f.log.clear();
  FrameInput r = c.Filter(At(3 * kMin + 10, 1, 1));
  test::ExpectTrue("swallowed", Empty(r));
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("log", f.log.c_str(), "B1=40;B2=50;");
}

static void TestRestoreFromOff() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  c.Filter(At(10 * kMin));
  f.log.clear();
  c.Restore();
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("log", f.log.c_str(), "L1=1;L2=1;B1=40;B2=50;");
  f.log.clear();
  c.Restore();
  test::ExpectStrEq("noop", f.log.c_str(), "");
}

static void TestHeldKeySwallowedUntilRelease() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  uint64_t t = 3 * kMin + 100;
  test::ExpectTrue("f1", Empty(c.Filter(At(t, 1, 1))));
  test::ExpectTrue("f2", Empty(c.Filter(At(t + 16, 0, 1))));
  test::ExpectTrue("f3", Empty(c.Filter(At(t + 32, 0, 1))));
  test::ExpectTrue("release", Empty(c.Filter(At(t + 48))));
  FrameInput r = c.Filter(At(t + 64, 2, 2));
  test::ExpectEqU("passes", r.keys_down, 2u);
}

static void TestTouchCountsAsActivity() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  test::ExpectTrue("swallow", Empty(c.Filter(At(3 * kMin + 1, 0, 0, true))));
  test::ExpectTrue("swallow2", Empty(c.Filter(At(3 * kMin + 2, 0, 0, true))));
  test::ExpectTrue("release", Empty(c.Filter(At(3 * kMin + 3))));
}

static void TestDimOffDisabled() {
  Fake f;
  Controller c(Ops(&f));
  c.Configure(0, 0);
  c.Filter(At(0));
  c.Filter(At(100 * kMin));
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("log", f.log.c_str(), "");
}

static void TestOffLeDimSkipsDim() {
  Fake f;
  Controller c(Ops(&f));
  c.Configure(5, 5);
  c.Filter(At(0));
  c.Filter(At(4 * kMin));
  test::ExpectEq("active", c.state(), kActive);
  c.Filter(At(5 * kMin));
  test::ExpectEq("off", c.state(), kOff);
  test::ExpectStrEq("log", f.log.c_str(), "L1=0;L2=0;");
  f.log.clear();
  c.Restore();
  test::ExpectStrEq("restore", f.log.c_str(), "L1=1;L2=1;");
}

static void TestDimOnlyWhenOffDisabled() {
  Fake f;
  Controller c(Ops(&f));
  c.Configure(2, 0);
  c.Filter(At(0));
  c.Filter(At(2 * kMin));
  test::ExpectEq("dim", c.state(), kDimmed);
  c.Filter(At(500 * kMin));
  test::ExpectEq("still dim", c.state(), kDimmed);
}

static void TestGetBrightnessZeroSkipsDim() {
  Fake f;
  f.bright[1] = 0;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("no set", f.log.c_str(), "");
  c.Filter(At(10 * kMin));
  test::ExpectEq("off", c.state(), kOff);
  test::ExpectStrEq("log", f.log.c_str(), "L1=0;L2=0;");
  f.log.clear();
  c.Restore();
  test::ExpectStrEq("restore", f.log.c_str(), "L1=1;L2=1;");
}

static void TestGetBrightnessFailureSkipsDim() {
  Fake f;
  f.get_ok = false;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("log", f.log.c_str(), "");
}

static void TestResetTimerAfterResume() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.ResetTimer(10 * kMin);
  c.Filter(At(12 * kMin));
  test::ExpectEq("active", c.state(), kActive);
  c.Filter(At(13 * kMin));
  test::ExpectEq("dim", c.state(), kDimmed);
}

static void TestConfigureWhileDimmedRestores() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  f.log.clear();
  c.Configure(1, 2);
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("log", f.log.c_str(), "B1=40;B2=50;");
}

static void TestSwallowedFramesKeepTimestamp() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  const uint64_t t = 3 * kMin + 100;
  FrameInput r = c.Filter(At(t, 1, 1));
  test::ExpectTrue("wake swallowed", Empty(r));
  test::ExpectTrue("wake ts", r.timestamp_ms == t);
  r = c.Filter(At(t + 16, 0, 1));
  test::ExpectTrue("held swallowed", Empty(r));
  test::ExpectTrue("held ts", r.timestamp_ms == t + 16);
  r = c.Filter(At(t + 32));
  test::ExpectTrue("release swallowed", Empty(r));
  test::ExpectTrue("release ts", r.timestamp_ms == t + 32);
}

static void TestAcceptsInput() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  test::ExpectTrue("active accepts", c.AcceptsInput());
  c.Filter(At(3 * kMin));
  test::ExpectFalse("dimmed rejects", c.AcceptsInput());
  c.Filter(At(3 * kMin + 1, 1, 1));
  test::ExpectFalse("swallowing rejects", c.AcceptsInput());
  c.Filter(At(3 * kMin + 2));
  test::ExpectTrue("after release accepts", c.AcceptsInput());
  c.Filter(At(20 * kMin));
  test::ExpectEq("off", c.state(), kOff);
  test::ExpectFalse("off rejects", c.AcceptsInput());
}

static void TestDimNeverBrightens() {
  Fake f;
  f.bright[1] = 8;
  f.bright[2] = 0x40;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  test::ExpectEq("dimmed", c.state(), kDimmed);
  test::ExpectStrEq("log", f.log.c_str(), "B1=8;B2=10;");
  f.log.clear();
  c.Restore();
  test::ExpectStrEq("restore", f.log.c_str(), "B1=8;B2=40;");
}

int main() {
  TestDimsAfterThreeMinutes();
  TestOffAfterTenMinutes();
  TestActivityResetsTimer();
  TestWakeFromDimRestoresBrightness();
  TestRestoreFromOff();
  TestHeldKeySwallowedUntilRelease();
  TestTouchCountsAsActivity();
  TestDimOffDisabled();
  TestOffLeDimSkipsDim();
  TestDimOnlyWhenOffDisabled();
  TestGetBrightnessZeroSkipsDim();
  TestGetBrightnessFailureSkipsDim();
  TestResetTimerAfterResume();
  TestConfigureWhileDimmedRestores();
  TestSwallowedFramesKeepTimestamp();
  TestAcceptsInput();
  TestDimNeverBrightens();
  printf("test_screen_idle_controller: OK\n");
  return 0;
}
