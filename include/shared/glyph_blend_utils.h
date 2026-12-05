#pragma once

// Glyph coverage blending in RGB565 with a per-pair blend space.
//
// Naive mixing of coverage in sRGB values (the original behaviour) makes
// light-on-dark text look thin but keeps dark-on-light text solid at 12 px.
// Mixing in linear light does the opposite: it fixes light-on-dark but washes
// out dark-on-light. So the blend space is chosen per pair: when the
// foreground is darker than the background the naive sRGB mix is used
// (identical to the old code); when it is lighter, linear light is used.
//
// ThemeLut holds the final RGB565 pixel for every 8-bit coverage value for one
// foreground/background pair (the common case: text on a flat theme
// background). BlendLinear is the exact-per-pixel fallback for any other
// backdrop (gradients, inline images, highlights).

#include <stdint.h>

namespace glyph_blend {

struct ThemeLut {
  uint16_t fg;
  uint16_t bg;
  bool valid;
  bool linear; // blend in linear light (fg lighter than bg), else naive sRGB
  uint16_t table[256]; // table[alpha] = blended RGB565; [0]=bg, [255]=fg

  ThemeLut() : fg(0), bg(0), valid(false), linear(false) {}
};

// Rebuild the table for this pair. No-op when already built for it.
void EnsureLut(ThemeLut *lut, uint16_t fg, uint16_t bg);

// Per-glyph fallback state: fg decoded once to linear light.
struct FgLinear {
  uint16_t fg;
  bool linear;
  int r, g, b; // linear: linear light 0..65535; else 8-bit sRGB
};

// True when the pair should blend in linear light (fg lighter than bg).
bool UseLinearBlend(uint16_t fg, uint16_t bg);

// The fallback decides its space from fg vs the theme bg (same rule as the
// LUT), not per backdrop pixel: backdrops are near the theme bg and this
// avoids a luminance computation per pixel.
FgLinear PrepareFg(uint16_t fg, uint16_t theme_bg);

// Blend fg over an arbitrary RGB565 backdrop in the pair's blend space.
uint16_t BlendLinear(const FgLinear &fg, uint16_t backdrop, uint8_t alpha);

// Convenience for tests/one-off callers.
uint16_t BlendLinear(uint16_t fg, uint16_t bg, uint8_t alpha);

// Original naive sRGB-space blend, kept as the reference for tests.
uint16_t BlendNaive(uint16_t fg, uint16_t bg, uint8_t alpha);

} // namespace glyph_blend
