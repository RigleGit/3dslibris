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
  int light_fail[3];  // calls to fail per screen; <0 = always
  int set_fail[3];
  int filter_fail[3];
  Fake() : get_ok(true) {
    bright[0] = 0; bright[1] = 0x40; bright[2] = 0x50;
    for (int i = 0; i < 3; i++) light_fail[i] = set_fail[i] = filter_fail[i] = 0;
  }
};

static bool ShouldFail(int *counter) {
  if (*counter < 0) return true;
  if (*counter > 0) { (*counter)--; return true; }
  return false;
}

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
  return !ShouldFail(&f->set_fail[s]);
}
bool Light(uint32_t s, bool on, void *c) {
  Fake *f = (Fake *)c;
  char b[48];
  snprintf(b, sizeof b, "L%u=%d;", s, on ? 1 : 0);
  f->log += b;
  return !ShouldFail(&f->light_fail[s]);
}
bool Filter(uint32_t s, bool on, void *c) {
  Fake *f = (Fake *)c;
  char b[48];
  snprintf(b, sizeof b, "F%u=%d;", s, on ? 1 : 0);
  f->log += b;
  return !ShouldFail(&f->filter_fail[s]);
}
LcdOps Ops(Fake *f) {
  LcdOps o;
  o.get_brightness = Get;
  o.set_brightness = Set;
  o.set_backlight = Light;
  o.set_filter = Filter;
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
  LcdOps ops = Ops(&f);
  ops.set_filter = nullptr;
  Controller c(ops);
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
  LcdOps ops = Ops(&f);
  ops.set_filter = nullptr;
  Controller c(ops);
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
  test::ExpectStrEq("log", f.log.c_str(), "B1=8;B2=10;F1=1;F2=1;");
  f.log.clear();
  c.Restore();
  test::ExpectStrEq("restore", f.log.c_str(), "F1=0;F2=0;B1=8;B2=40;");
}


static void TestTopBacklightFailureRetried() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  c.Filter(At(10 * kMin));
  f.light_fail[kScreenTop] = 1;
  f.log.clear();
  c.Restore();
  test::ExpectEq("still off", c.state(), kOff);
  test::ExpectTrue("input blocked", !c.AcceptsInput());
  test::ExpectStrEq("first", f.log.c_str(), "L1=1;L2=1;B1=40;B2=50;");
  f.log.clear();
  c.Restore();
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("only the failed backlight", f.log.c_str(), "L1=1;");
  f.log.clear();
  c.Restore();
  test::ExpectStrEq("noop", f.log.c_str(), "");
}

static void TestBrightnessFailureRetriedWithSavedValue() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  f.set_fail[kScreenBottom] = 1;
  f.log.clear();
  c.Restore();
  test::ExpectEq("still dimmed", c.state(), kDimmed);
  f.log.clear();
  c.Restore();
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("retry only bottom", f.log.c_str(), "B2=50;");
}

static void TestFilterRetriesWithoutActivity() {
  Fake f;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  c.Filter(At(10 * kMin));
  f.light_fail[kScreenBottom] = 1;
  uint64_t t = 10 * kMin + 100;
  test::ExpectTrue("wake swallowed", Empty(c.Filter(At(t, 1, 1))));
  test::ExpectEq("pending", c.state(), kOff);
  test::ExpectTrue("held swallowed", Empty(c.Filter(At(t + 16, 0, 1))));
  test::ExpectEq("retried while held", c.state(), kActive);
  test::ExpectTrue("release", Empty(c.Filter(At(t + 32))));
  FrameInput r = c.Filter(At(t + 48, 2, 2));
  test::ExpectEqU("passes", r.keys_down, 2u);
}

static void TestPermanentFailureGivesUp() {
  Fake f;
  f.light_fail[kScreenTop] = -1;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  c.Filter(At(10 * kMin));
  uint64_t t = 10 * kMin + 100;
  c.Filter(At(t, 1, 1));
  int frames = 0;
  while (c.state() != kActive && frames < 20) {
    c.Filter(At(t + 16 * (frames + 1)));
    frames++;
  }
  test::ExpectEq("gave up", c.state(), kActive);
  test::ExpectTrue("bounded", frames <= 3);
  test::ExpectTrue("input accepted eventually", c.Filter(At(t + 2000)).keys_down == 0);
  FrameInput r = c.Filter(At(t + 2016, 4, 4));
  test::ExpectEqU("passes", r.keys_down, 4u);
  test::ExpectTrue("accepts", c.AcceptsInput());
}

// #196: at the lowest brightness the backlight has nowhere to go, so the
// picture itself is darkened.
static void TestLowBrightnessAddsFilter() {
  Fake f;
  f.bright[1] = f.bright[2] = kDimRaw;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  test::ExpectEq("dimmed", c.state(), kDimmed);
  test::ExpectStrEq("dim", f.log.c_str(), "B1=10;B2=10;F1=1;F2=1;");
  f.log.clear();
  c.Filter(At(10 * kMin));
  test::ExpectStrEq("off", f.log.c_str(), "L1=0;L2=0;");
  f.log.clear();
  c.Filter(At(10 * kMin + 10, 1, 1));
  test::ExpectEq("active", c.state(), kActive);
  // The picture is right again before the backlight shows it.
  test::ExpectStrEq("wake", f.log.c_str(),
                    "F1=0;F2=0;L1=1;L2=1;B1=10;B2=10;");
}

static void TestFilterThreshold() {
  Fake f;
  f.bright[1] = f.bright[2] = kFilterBelowRaw;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  test::ExpectStrEq("backlight is enough", f.log.c_str(), "B1=10;B2=10;");
  Fake g;
  g.bright[1] = kFilterBelowRaw - 1;  // both screens, so they keep matching
  g.bright[2] = kFilterBelowRaw;
  Controller d(Ops(&g));
  d.Filter(At(0));
  d.Filter(At(3 * kMin));
  test::ExpectStrEq("both filtered", g.log.c_str(), "B1=10;B2=10;F1=1;F2=1;");
}

static void TestFilterNotAppliedIsNotRemoved() {
  Fake f;
  f.bright[1] = f.bright[2] = kDimRaw;
  f.filter_fail[kScreenTop] = 1;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  test::ExpectEq("still dimmed", c.state(), kDimmed);
  f.log.clear();
  c.Restore();
  test::ExpectStrEq("only bottom", f.log.c_str(), "F2=0;B1=10;B2=10;");
  LcdOps none = Ops(&f);
  none.set_filter = nullptr;
  Controller d(none);
  d.Filter(At(0));
  f.log.clear();
  d.Filter(At(3 * kMin));
  d.Restore();
  test::ExpectStrEq("no filter support", f.log.c_str(),
                    "B1=10;B2=10;B1=10;B2=10;");
}

static void TestFilterRemovalRetried() {
  Fake f;
  f.bright[1] = f.bright[2] = kDimRaw;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  f.filter_fail[kScreenBottom] = 1;
  c.Restore();
  test::ExpectEq("still dimmed", c.state(), kDimmed);
  f.log.clear();
  c.Restore();
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("retry only bottom", f.log.c_str(), "F2=0;");
}

static void TestUnknownBrightnessUsesFilterOnly() {
  Fake f;
  f.get_ok = false;
  Controller c(Ops(&f));
  c.Filter(At(0));
  c.Filter(At(3 * kMin));
  test::ExpectEq("dimmed", c.state(), kDimmed);
  test::ExpectStrEq("dim", f.log.c_str(), "F1=1;F2=1;");
  f.log.clear();
  c.Filter(At(3 * kMin + 10, 1, 1));
  test::ExpectEq("active", c.state(), kActive);
  test::ExpectStrEq("backlight untouched", f.log.c_str(), "F1=0;F2=0;");
  Fake g;
  g.get_ok = false;
  g.filter_fail[kScreenTop] = g.filter_fail[kScreenBottom] = 1;
  Controller d(Ops(&g));
  d.Filter(At(0));
  d.Filter(At(3 * kMin));
  test::ExpectEq("nothing to dim with", d.state(), kActive);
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
  TestTopBacklightFailureRetried();
  TestBrightnessFailureRetriedWithSavedValue();
  TestFilterRetriesWithoutActivity();
  TestPermanentFailureGivesUp();
  TestLowBrightnessAddsFilter();
  TestFilterThreshold();
  TestFilterNotAppliedIsNotRemoved();
  TestFilterRemovalRetried();
  TestUnknownBrightnessUsesFilterOnly();
  printf("test_screen_idle_controller: OK\n");
  return 0;
}
