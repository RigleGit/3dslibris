#pragma once

// Publisher colour handling for the reader. Colour arguments carried by
// TEXT_COLOR / TEXT_BG_COLOR are TEXT_COLOR_FLAG | 0xRRGGBB (0 = none).
// Everything here is pure so host tests can exercise the contrast rules.

#include "shared/text_token_constants.h"

#include <stdint.h>

namespace publisher_color_utils {

// Minimum contrast against the page before a publisher colour is trusted;
// below it the theme ink is used so text never disappears. Kept low on
// purpose: books use mid tones (teal #7bbcb1 is ~2.2:1 on white) that must
// still show, while white-on-white or near-black-on-black (~1.0) fall back.
static const int kMinContrastX100 = 150;

inline uint16_t Rgb888ToRgb565(uint32_t rgb) {
  const uint32_t r = (rgb >> 16) & 0xFF;
  const uint32_t g = (rgb >> 8) & 0xFF;
  const uint32_t b = rgb & 0xFF;
  return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

inline uint32_t Rgb565ToRgb888(uint16_t c) {
  const uint32_t r5 = (c >> 11) & 0x1F;
  const uint32_t g6 = (c >> 5) & 0x3F;
  const uint32_t b5 = c & 0x1F;
  const uint32_t r = (r5 << 3) | (r5 >> 2);
  const uint32_t g = (g6 << 2) | (g6 >> 4);
  const uint32_t b = (b5 << 3) | (b5 >> 2);
  return (r << 16) | (g << 8) | b;
}

// Relative luminance x1000 using gamma-2 channel linearisation.
inline int LuminanceX1000(uint32_t rgb) {
  const int r = (int)((rgb >> 16) & 0xFF);
  const int g = (int)((rgb >> 8) & 0xFF);
  const int b = (int)(rgb & 0xFF);
  const long lr = (long)r * r, lg = (long)g * g, lb = (long)b * b;
  // 255*255 = 65025 is full scale; weights 0.2126 / 0.7152 / 0.0722.
  return (int)((lr * 2126 + lg * 7152 + lb * 722) / 650250L);
}

// Contrast ratio x100 (21.00 -> 2100) between two RGB888 colours.
inline int ContrastX100(uint32_t a, uint32_t b) {
  int la = LuminanceX1000(a), lb = LuminanceX1000(b);
  if (la < lb) { const int t = la; la = lb; lb = t; }
  return (int)(((long)(la + 50) * 100) / (lb + 50));
}

struct GlyphColors {
  bool glyph_override;   // draw glyphs with glyph_color instead of theme ink
  uint16_t glyph_color;
  bool bar_active;       // fill a bar behind each glyph
  uint16_t bar_color;
};

// Resolves publisher text colour and background against the page background
// and theme ink (both RGB565). `color_arg` / `bg_arg` are token arguments.
inline GlyphColors Resolve(uint32_t color_arg, uint32_t bg_arg,
                           uint16_t page_bg565, uint16_t ink565) {
  GlyphColors out;
  out.glyph_override = false;
  out.glyph_color = ink565;
  out.bar_active = false;
  out.bar_color = ink565;

  const uint32_t page_bg = Rgb565ToRgb888(page_bg565);
  const bool text_set = color_arg != 0;
  const bool bg_set = bg_arg != 0;
  const uint32_t text_rgb = color_arg & 0xFFFFFF;
  const uint32_t bg_rgb = bg_arg & 0xFFFFFF;

  uint16_t text565 = ink565;
  if (text_set) {
    out.glyph_override = true;
    if (ContrastX100(text_rgb, page_bg) >= kMinContrastX100)
      text565 = Rgb888ToRgb565(text_rgb);
    out.glyph_color = text565;
  }
  if (!bg_set)
    return out;

  const bool hidden = text_set && text_rgb == bg_rgb;
  if (ContrastX100(bg_rgb, page_bg) >= kMinContrastX100) {
    out.bar_active = true;
    out.bar_color = Rgb888ToRgb565(bg_rgb);
  } else if (hidden) {
    // Redaction bar the same colour as the page (or nearly): keep it visible
    // as theme ink so the censored text stays obviously censored.
    out.bar_active = true;
    out.bar_color = ink565;
  }
  if (!out.bar_active)
    return out;

  out.glyph_override = true;
  if (hidden) {
    out.glyph_color = out.bar_color;
    return out;
  }
  const uint32_t bar_rgb = Rgb565ToRgb888(out.bar_color);
  if (text_set && ContrastX100(text_rgb, bar_rgb) >= kMinContrastX100) {
    out.glyph_color = Rgb888ToRgb565(text_rgb);
  } else {
    // No usable text colour on this bar: pick black or white.
    out.glyph_color = ContrastX100(0xFFFFFF, bar_rgb) >=
                              ContrastX100(0x000000, bar_rgb)
                          ? 0xFFFF
                          : 0x0000;
  }
  return out;
}

} // namespace publisher_color_utils
