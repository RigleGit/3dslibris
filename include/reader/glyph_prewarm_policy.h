/*
    3dslibris - glyph_prewarm_policy.h
    New 3DS reader module by Rigle.

    Summary:
    - Pure constants and decisions for the idle glyph prewarm (host-testable).
*/

#pragma once

#include <stdint.h>

namespace glyph_prewarm {

// Reader must be idle this long before any prewarm work starts.
static const uint64_t kIdleMs = 250;
// Work slice per main-loop iteration.
static const uint64_t kSliceMs = 4;
// Per page: stop after this many cache insertions (1/4 of the 512-entry LRU),
// so the glyphs of the page being read are never evicted.
static const unsigned kMaxNewGlyphs = 128;

inline bool IsIdle(uint64_t now_ms, uint64_t last_activity_ms) {
  return now_ms >= last_activity_ms && now_ms - last_activity_ms >= kIdleMs;
}

// Next page in the reading direction (dir < 0 = backward), or -1 at the ends.
inline int TargetPage(int position, int dir, int page_count) {
  const int target = position + (dir < 0 ? -1 : 1);
  return (target < 0 || target >= page_count) ? -1 : target;
}

// Direction of the last turn; non-adjacent jumps count as forward reading.
inline int DirectionAfterMove(int old_position, int new_position) {
  return new_position < old_position ? -1 : 1;
}

} // namespace glyph_prewarm
