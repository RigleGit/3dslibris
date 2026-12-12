#include "settings/screen_idle_prefs_utils.h"

#include <stdio.h>

namespace settings {
namespace {

const uint8_t kDimChoices[] = {0, 1, 2, 3, 5, 10};
const uint8_t kOffChoices[] = {0, 5, 10, 15, 30, 60};

template <unsigned N>
uint8_t Nearest(const uint8_t (&choices)[N], int value) {
  // Ties go to the lower choice; the list is ascending so the first best wins.
  uint8_t best = choices[0];
  int best_dist = -1;
  for (unsigned i = 0; i < N; ++i) {
    int d = value - (int)choices[i];
    if (d < 0) d = -d;
    if (best_dist < 0 || d < best_dist) {
      best = choices[i];
      best_dist = d;
    }
  }
  return best;
}

template <unsigned N>
uint8_t Next(const uint8_t (&choices)[N], uint8_t current) {
  const uint8_t valid = Nearest(choices, current);
  for (unsigned i = 0; i < N; ++i)
    if (choices[i] == valid) return choices[(i + 1) % N];
  return choices[0];
}

} // namespace

uint8_t NearestDimScreensMin(int minutes) { return Nearest(kDimChoices, minutes); }
uint8_t NextDimScreensMin(uint8_t current) { return Next(kDimChoices, current); }
uint8_t NearestScreensOffMin(int minutes) { return Nearest(kOffChoices, minutes); }
uint8_t NextScreensOffMin(uint8_t current) { return Next(kOffChoices, current); }

std::string ScreenIdleMinutesLabel(uint8_t minutes) {
  if (minutes == 0) return "off";
  char buf[16];
  snprintf(buf, sizeof(buf), "%u min", (unsigned)minutes);
  return buf;
}

} // namespace settings
