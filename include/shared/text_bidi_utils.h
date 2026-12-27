#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace text_bidi_utils {

struct BidiRun {
  size_t start;       // índice en array de codepoints
  size_t length;
  int bidi_level;     // 0=LTR, odd=RTL
};

// Fast check: ¿hay algún codepoint RTL en el rango?
// RTL = Hebrew (U+0590-U+05FF), Arabic (U+0600-U+06FF), etc.
bool ContainsRTL(const uint32_t *codepoints, size_t count);

// Analiza codepoints y produce runs direccionales usando fz_bidi_fragment_text de MuPDF.
// base_rtl fuerza la dirección base (0 LTR, 1 RTL); -1 la deduce del texto.
// Devuelve false si no hay contexto MuPDF disponible (fallback: un solo run LTR).
bool AnalyzeBidiRuns(const uint32_t *codepoints, size_t count,
                     std::vector<BidiRun> *runs, int base_rtl = -1);

// Reordena glyphs dentro de una línea según UAX#9 L2 y cambia por su pareja los
// signos especulares de nivel impar (L4). Llamar una sola vez por línea.
// Los codepoints entran al page buffer en orden visual.
void ReorderLineForDisplay(std::vector<uint32_t> &codepoints,
                           size_t line_start, size_t line_end,
                           const std::vector<BidiRun> &runs);

} // namespace text_bidi_utils
