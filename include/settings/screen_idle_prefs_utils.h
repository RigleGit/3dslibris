#pragma once

#include <stdint.h>
#include <string>

namespace settings {

// Minutes of inactivity before the screens dim / turn off. 0 means Off.
uint8_t NearestDimScreensMin(int minutes);
uint8_t NextDimScreensMin(uint8_t current);
uint8_t NearestScreensOffMin(int minutes);
uint8_t NextScreensOffMin(uint8_t current);
// "off" or "N min".
std::string ScreenIdleMinutesLabel(uint8_t minutes);

} // namespace settings
