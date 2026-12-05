#include <assert.h>
#include <stdio.h>

#include "shared/glyph_blend_utils.h"

static int Lum(uint16_t c) {
  // Perceptual-ish ordering helper: sum of 8-bit-expanded channels.
  const int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
  return r * 8 + g * 4 + b * 8;
}

static void CheckPair(uint16_t fg, uint16_t bg) {
  glyph_blend::ThemeLut lut;
  glyph_blend::EnsureLut(&lut, fg, bg);
  assert(lut.valid);
  assert(lut.table[0] == bg);
  assert(lut.table[255] == fg);
  // Monotonic from bg luminance toward fg luminance.
  const bool darker = Lum(fg) < Lum(bg);
  for (int a = 1; a < 256; ++a) {
    const int prev = Lum(lut.table[a - 1]);
    const int cur = Lum(lut.table[a]);
    assert(darker ? cur <= prev : cur >= prev);
  }
  // LUT and the per-pixel fallback agree for the same backdrop.
  for (int a = 0; a < 256; ++a)
    assert(lut.table[a] == glyph_blend::BlendLinear(fg, bg, (uint8_t)a));
  // Dark-on-light pairs must equal the original naive sRGB blend exactly.
  assert(lut.linear == glyph_blend::UseLinearBlend(fg, bg));
  if (darker)
    for (int a = 0; a < 256; ++a)
      assert(lut.table[a] == glyph_blend::BlendNaive(fg, bg, (uint8_t)a));
}

int main() {
  CheckPair(0x0000, 0xFFFF); // light theme
  CheckPair(0xFFFF, 0x0000); // dark theme
  CheckPair(0xC618, 0x0000); // gray on black
  CheckPair(0x4208, 0xF79E); // sepia-ish pair (dark on light)
  CheckPair(0x0000, 0xF79E);
  CheckPair(0xE71C, 0x2104); // dark sepia-ish (light on dark)
  assert(!glyph_blend::UseLinearBlend(0x0000, 0xFFFF));
  assert(glyph_blend::UseLinearBlend(0xFFFF, 0x0000));

  // Dark on light stays the naive sRGB midpoint (~128).
  const uint16_t mid = glyph_blend::BlendLinear(0x0000, 0xFFFF, 128);
  const int g8 = (((mid >> 5) & 63) << 2);
  assert(g8 > 120 && g8 < 136);
  // Light on dark is brightened by linear-light mixing (~188, not 128).
  const uint16_t mid2 = glyph_blend::BlendLinear(0xFFFF, 0x0000, 128);
  assert((((mid2 >> 5) & 63) << 2) > 170);

  // Non-bg backdrop keeps endpoints and stays between backdrop and fg.
  assert(glyph_blend::BlendLinear(0x0000, 0x8410, 0) == 0x8410);
  assert(glyph_blend::BlendLinear(0x0000, 0x8410, 255) == 0x0000);
  const int l = Lum(glyph_blend::BlendLinear(0x0000, 0x8410, 100));
  assert(l < Lum(0x8410) && l > 0);

  // Rebuilding for a new pair refreshes the table.
  glyph_blend::ThemeLut lut;
  glyph_blend::EnsureLut(&lut, 0x0000, 0xFFFF);
  glyph_blend::EnsureLut(&lut, 0xFFFF, 0x0000);
  assert(lut.table[0] == 0x0000 && lut.table[255] == 0xFFFF);

  printf("PASS: glyph blend LUT endpoints, monotonicity, per-pair gamma, naive equality, fallback\n");
  return 0;
}
