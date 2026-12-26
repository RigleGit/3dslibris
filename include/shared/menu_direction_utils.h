#pragma once

#include <stdint.h>

#include "shared/orientation_utils.h"

// D-pad and Circle Pad directions as seen on a menu drawn for a console held
// turned: turned left, physical right is up on screen; turned right, physical
// left is. Lists take up/left as previous and down/right as next.
namespace menu_direction {

struct Directions {
  bool up, down, left, right;
};

template <typename KeyMap>
inline Directions Read(uint32_t keys, const KeyMap &key,
                       unsigned char orientation) {
  const bool physical_up = (keys & (key.dup | key.up)) != 0;
  const bool physical_down = (keys & (key.ddown | key.down)) != 0;
  const bool physical_left = (keys & (key.dleft | key.left)) != 0;
  const bool physical_right = (keys & (key.dright | key.right)) != 0;
  if (orientation_utils::IsTurnedRight(orientation))
    return {physical_left, physical_right, physical_down, physical_up};
  return {physical_right, physical_left, physical_up, physical_down};
}

} // namespace menu_direction
