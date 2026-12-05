#include "shared/glyph_blend_utils.h"

#include <math.h>

namespace glyph_blend {
namespace {

// 5/6-bit channel value (expanded to 8 bits like the rest of the renderer)
// to linear light 0..65535.
uint16_t g_lin5[32];
uint16_t g_lin6[64];
// Linear light (12-bit index) to the nearest 5/6-bit sRGB channel value.
uint8_t g_enc5[4096];
uint8_t g_enc6[4096];
bool g_tables_ready = false;

double SrgbToLinear(double c) {
  return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

double LinearToSrgb(double c) {
  return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

void EnsureTables() {
  if (g_tables_ready)
    return;
  for (int i = 0; i < 32; ++i) {
    const int v8 = (i << 3) | (i >> 2);
    g_lin5[i] = (uint16_t)(SrgbToLinear(v8 / 255.0) * 65535.0 + 0.5);
  }
  for (int i = 0; i < 64; ++i) {
    const int v8 = (i << 2) | (i >> 4);
    g_lin6[i] = (uint16_t)(SrgbToLinear(v8 / 255.0) * 65535.0 + 0.5);
  }
  for (int i = 0; i < 4096; ++i) {
    const double s = LinearToSrgb((i + 0.5) / 4096.0);
    int e5 = (int)(s * 31.0 + 0.5);
    int e6 = (int)(s * 63.0 + 0.5);
    g_enc5[i] = (uint8_t)(e5 < 0 ? 0 : (e5 > 31 ? 31 : e5));
    g_enc6[i] = (uint8_t)(e6 < 0 ? 0 : (e6 > 63 ? 63 : e6));
  }
  g_tables_ready = true;
}

inline int Expand5(int v) { return (v << 3) | (v >> 2); }
inline int Expand6(int v) { return (v << 2) | (v >> 4); }
inline int Div255(int x) { return (x * 257 + 128) >> 16; }

inline uint16_t MixNaive(const FgLinear &f, uint16_t bd, int a) {
  const int ia = 255 - a;
  const int r = Div255(f.r * a + Expand5((bd >> 11) & 0x1F) * ia + 127);
  const int g = Div255(f.g * a + Expand6((bd >> 5) & 0x3F) * ia + 127);
  const int b = Div255(f.b * a + Expand5(bd & 0x1F) * ia + 127);
  return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

inline int Luma(uint16_t c) {
  return Expand5((c >> 11) & 0x1F) * 77 + Expand6((c >> 5) & 0x3F) * 150 +
         Expand5(c & 0x1F) * 29;
}

inline uint16_t Mix(const FgLinear &f, int br, int bg, int bb, int a) {
  const int ia = 255 - a;
  const int r = (f.r * a + br * ia + 127) / 255;
  const int g = (f.g * a + bg * ia + 127) / 255;
  const int b = (f.b * a + bb * ia + 127) / 255;
  return (uint16_t)(((uint16_t)g_enc5[r >> 4] << 11) |
                    ((uint16_t)g_enc6[g >> 4] << 5) | g_enc5[b >> 4]);
}

} // namespace

bool UseLinearBlend(uint16_t fg, uint16_t bg) { return Luma(fg) > Luma(bg); }

FgLinear PrepareFg(uint16_t fg, uint16_t theme_bg) {
  EnsureTables();
  FgLinear f;
  f.fg = fg;
  f.linear = UseLinearBlend(fg, theme_bg);
  if (f.linear) {
    f.r = g_lin5[(fg >> 11) & 0x1F];
    f.g = g_lin6[(fg >> 5) & 0x3F];
    f.b = g_lin5[fg & 0x1F];
  } else {
    f.r = Expand5((fg >> 11) & 0x1F);
    f.g = Expand6((fg >> 5) & 0x3F);
    f.b = Expand5(fg & 0x1F);
  }
  return f;
}

uint16_t BlendLinear(const FgLinear &fg, uint16_t backdrop, uint8_t alpha) {
  if (alpha == 0)
    return backdrop;
  if (alpha == 255)
    return fg.fg;
  if (!fg.linear)
    return MixNaive(fg, backdrop, alpha);
  return Mix(fg, g_lin5[(backdrop >> 11) & 0x1F], g_lin6[(backdrop >> 5) & 0x3F],
             g_lin5[backdrop & 0x1F], alpha);
}

uint16_t BlendLinear(uint16_t fg, uint16_t bg, uint8_t alpha) {
  return BlendLinear(PrepareFg(fg, bg), bg, alpha);
}

uint16_t BlendNaive(uint16_t fg, uint16_t bg, uint8_t alpha) {
  FgLinear f;
  f.fg = fg;
  f.linear = false;
  f.r = Expand5((fg >> 11) & 0x1F);
  f.g = Expand6((fg >> 5) & 0x3F);
  f.b = Expand5(fg & 0x1F);
  return MixNaive(f, bg, alpha);
}

void EnsureLut(ThemeLut *lut, uint16_t fg, uint16_t bg) {
  if (lut->valid && lut->fg == fg && lut->bg == bg)
    return;
  const FgLinear f = PrepareFg(fg, bg);
  lut->linear = f.linear;
  lut->fg = fg;
  lut->bg = bg;
  lut->table[0] = bg;
  for (int a = 1; a < 255; ++a)
    lut->table[a] = BlendLinear(f, bg, (uint8_t)a);
  lut->table[255] = fg;
  lut->valid = true;
}

} // namespace glyph_blend
