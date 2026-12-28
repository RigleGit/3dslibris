#pragma once

#include <stddef.h>
#include <stdint.h>

namespace page_alignment_utils {

// Pixel size of superscript and subscript letters over a base size.
unsigned char ScriptPixelSize(unsigned char base);

// The sizes in force where a line starts. Without a base size, script letters
// cannot be told apart and are measured like the rest.
struct LineSize {
  unsigned char base; // text size outside any script; 0 if unknown
  bool script;        // inside a superscript or subscript
  LineSize(unsigned char base_size = 0, bool in_script = false)
      : base(base_size), script(in_script) {}
};

// Advance of a glyph at `pixel_size`, or at the size in force at the start of
// the line when it is 0.
typedef int (*MeasureGlyphFn)(uint32_t codepoint, unsigned char style,
                              unsigned char pixel_size, void *ctx);

int MeasureAlignedLineWidth(const uint32_t *buf, size_t length, size_t start,
                            bool bold, bool italic, bool mono,
                            MeasureGlyphFn measure, void *ctx,
                            LineSize size = LineSize());

int MeasureFirstVisualLineWidth(const uint32_t *buf, size_t length, size_t start,
                                bool bold, bool italic, bool mono,
                                int available_width,
                                MeasureGlyphFn measure, void *ctx,
                                LineSize size = LineSize());

// Result of scanning one wrapped line for justification.
struct JustifyLineScan {
  int width;         // Advance of the line without trailing spaces.
  int gaps;          // Spaces between words that may be widened.
  bool justifiable;  // Closed by a soft wrap and made of plain text only.
};

// Scans the line that starts at `start`. A line is justifiable only when it
// ends in TEXT_SOFT_WRAP + '\n' and holds no image, rule, preformatted text
// or RTL paragraph marker; the last line of a paragraph and lines before a
// <br> end in a hard '\n' and are never stretched.
JustifyLineScan ScanJustifyLine(const uint32_t *buf, size_t length,
                                size_t start, bool bold, bool italic,
                                bool mono, MeasureGlyphFn measure, void *ctx,
                                LineSize size = LineSize());

// Splits `available - line_width` over `gaps`: each gap grows by `base`, and
// the first `remainder` gaps by one more pixel. Returns false (no change) when
// there is nothing to distribute, the line already overflows, or the stretch
// per gap would exceed `max_extra_per_gap` (0 = no limit).
bool ComputeJustifySpacing(int line_width, int available, int gaps,
                           int max_extra_per_gap, int *base, int *remainder);

int ComputeAlignedLineStartX(int base_margin_left, int base_margin_right,
                             int current_line_start_x, int display_width,
                             int line_width, int paragraph_align);

uint8_t ResolveBandImageAlignMode(uint8_t explicit_align_mode,
                                  int paragraph_align);

} // namespace page_alignment_utils
