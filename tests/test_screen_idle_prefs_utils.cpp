#include "settings/screen_idle_prefs_utils.h"
#include "test_assert.h"

int main() {
  using namespace settings;
  // Valid values stay as they are.
  test::ExpectEq("dim 5 valid", NearestDimScreensMin(5), 5);
  test::ExpectEq("dim off valid", NearestDimScreensMin(0), 0);
  test::ExpectEq("off 30 valid", NearestScreensOffMin(30), 30);
  // Unknown values snap to the nearest choice; ties go to the lower one.
  test::ExpectEq("dim 7 -> 5", NearestDimScreensMin(7), 5);
  test::ExpectEq("dim 4 tie -> 3", NearestDimScreensMin(4), 3);
  test::ExpectEq("dim 200 -> 10", NearestDimScreensMin(200), 10);
  test::ExpectEq("dim negative -> 0", NearestDimScreensMin(-4), 0);
  test::ExpectEq("off 7 -> 5", NearestScreensOffMin(7), 5);
  test::ExpectEq("off 20 tie -> 15", NearestScreensOffMin(20), 15);
  test::ExpectEq("off 255 -> 60", NearestScreensOffMin(255), 60);
  // Cycling visits every choice once and wraps.
  uint8_t d = 0;
  int steps = 0;
  do { d = NextDimScreensMin(d); ++steps; } while (d != 0 && steps < 50);
  test::ExpectEq("dim cycle length", steps, 6);
  uint8_t o = 0;
  steps = 0;
  do { o = NextScreensOffMin(o); ++steps; } while (o != 0 && steps < 50);
  test::ExpectEq("off cycle length", steps, 6);
  test::ExpectEq("dim 3 -> 5", NextDimScreensMin(3), 5);
  test::ExpectEq("dim 10 wraps to off", NextDimScreensMin(10), 0);
  test::ExpectEq("dim unknown 7 -> after 5", NextDimScreensMin(7), 10);
  test::ExpectEq("off 10 -> 15", NextScreensOffMin(10), 15);
  test::ExpectTrue("label off", ScreenIdleMinutesLabel(0) == "off");
  test::ExpectTrue("label 5", ScreenIdleMinutesLabel(5) == "5 min");
  return 0;
}
