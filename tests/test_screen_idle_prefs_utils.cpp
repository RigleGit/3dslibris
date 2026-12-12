#include "settings/screen_idle_prefs_utils.h"
#include "test_assert.h"

int main() {
  using namespace settings;
  // Valid values stay as they are.
  test::ExpectEq("dim 5 valid", NearestDimScreensMin(5), 5);
  test::ExpectEq("dim 1 valid", NearestDimScreensMin(1), 1);
  test::ExpectEq("dim off valid", NearestDimScreensMin(0), 0);
  test::ExpectEq("off 30 valid", NearestScreensOffMin(30), 30);
  // Unknown values snap to the nearest choice; ties go to the lower one.
  test::ExpectEq("dim 7 -> 5", NearestDimScreensMin(7), 5);
  test::ExpectEq("dim 2 tie -> 1", NearestDimScreensMin(2), 1);
  test::ExpectEq("dim 4 tie -> 3", NearestDimScreensMin(4), 3);
  test::ExpectEq("dim 10 -> 5", NearestDimScreensMin(10), 5);
  test::ExpectEq("dim 200 -> 5", NearestDimScreensMin(200), 5);
  test::ExpectEq("dim negative -> 0", NearestDimScreensMin(-4), 0);
  test::ExpectEq("off 7 -> 5", NearestScreensOffMin(7), 5);
  test::ExpectEq("off 20 tie -> 15", NearestScreensOffMin(20), 15);
  test::ExpectEq("off 255 -> 30", NearestScreensOffMin(255), 30);
  test::ExpectEq("off 60 -> 30", NearestScreensOffMin(60), 30);
  // Cycling visits every choice once and wraps.
  uint8_t d = 0;
  int steps = 0;
  do { d = NextDimScreensMin(d); ++steps; } while (d != 0 && steps < 50);
  test::ExpectEq("dim cycle length", steps, 4);
  uint8_t o = 0;
  steps = 0;
  do { o = NextScreensOffMin(o); ++steps; } while (o != 0 && steps < 50);
  test::ExpectEq("off cycle length", steps, 5);
  test::ExpectEq("dim 3 -> 5", NextDimScreensMin(3), 5);
  test::ExpectEq("dim 5 wraps to off", NextDimScreensMin(5), 0);
  test::ExpectEq("dim unknown 2 -> after 1", NextDimScreensMin(2), 3);
  test::ExpectEq("off 10 -> 15", NextScreensOffMin(10), 15);
  test::ExpectEq("off 30 wraps to off", NextScreensOffMin(30), 0);
  test::ExpectTrue("label off", ScreenIdleMinutesLabel(0) == "off");
  test::ExpectTrue("label 5", ScreenIdleMinutesLabel(5) == "5 min");
  return 0;
}
