#pragma once

// Pure helpers to read glyph advances from an in-memory sfnt hhea/hmtx pair,
// so fallback faces do not need a glyph load (file seek+read) per codepoint.

#include <stddef.h>
#include <stdint.h>

namespace sfnt_advance {

// hhea.numberOfHMetrics lives at byte offset 34 (big endian u16).
inline bool ParseNumHMetrics(const uint8_t *hhea, size_t hhea_size,
                             uint16_t *out) {
  if (!hhea || !out || hhea_size < 36)
    return false;
  const uint16_t n = (uint16_t)((hhea[34] << 8) | hhea[35]);
  if (n == 0)
    return false;
  *out = n;
  return true;
}

// Each long metric is {u16 advanceWidth, i16 lsb}. Glyphs at or past
// numberOfHMetrics reuse the last advanceWidth.
inline bool LookupAdvanceWidth(const uint8_t *hmtx, size_t hmtx_size,
                               uint16_t num_h_metrics, uint32_t glyph_index,
                               uint16_t *out) {
  if (!hmtx || !out || num_h_metrics == 0 ||
      hmtx_size < (size_t)num_h_metrics * 4)
    return false;
  const uint32_t idx =
      glyph_index < num_h_metrics ? glyph_index : (uint32_t)num_h_metrics - 1;
  const uint8_t *p = hmtx + (size_t)idx * 4;
  *out = (uint16_t)((p[0] << 8) | p[1]);
  return true;
}

// FT_MulFix(width, x_scale) for non-negative inputs (16.16 scale), result in
// 26.6 pixels.
inline int32_t ScaleToF26Dot6(uint16_t advance_width, int32_t x_scale) {
  const int64_t v = (int64_t)advance_width * x_scale;
  return (int32_t)((v + 0x8000) >> 16);
}

// Pixel advance as FreeType's hinted path reports it: round the 26.6 value
// to a whole pixel.
inline int ScaledAdvancePx(uint16_t advance_width, int32_t x_scale) {
  return (ScaleToF26Dot6(advance_width, x_scale) + 32) >> 6;
}

} // namespace sfnt_advance
