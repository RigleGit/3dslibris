#include "reader/glyph_prewarm_policy.h"

#include <cstdio>
#include <cstdlib>

#define EXPECT(cond)                                                          \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);     \
      std::exit(1);                                                           \
    }                                                                         \
  } while (0)

int main() {
  using namespace glyph_prewarm;
  // Idle gate.
  EXPECT(!IsIdle(1000, 1000));
  EXPECT(!IsIdle(1000 + kIdleMs - 1, 1000));
  EXPECT(IsIdle(1000 + kIdleMs, 1000));
  EXPECT(!IsIdle(900, 1000)); // clock never runs backwards into "idle"
  // Target page follows the reading direction and stops at the ends.
  EXPECT(TargetPage(5, 1, 10) == 6);
  EXPECT(TargetPage(5, -1, 10) == 4);
  EXPECT(TargetPage(9, 1, 10) == -1);
  EXPECT(TargetPage(0, -1, 10) == -1);
  EXPECT(TargetPage(0, 1, 1) == -1);
  // Direction of the last move; jumps and no-ops read forward.
  EXPECT(DirectionAfterMove(5, 4) == -1);
  EXPECT(DirectionAfterMove(5, 6) == 1);
  EXPECT(DirectionAfterMove(5, 50) == 1);
  EXPECT(DirectionAfterMove(5, 5) == 1);
  // The per-page insertion cap is a quarter of the 512-entry glyph LRU.
  EXPECT(kMaxNewGlyphs * 4 == 512);
  EXPECT(kSliceMs <= 4);
  std::puts("ok");
  return 0;
}
