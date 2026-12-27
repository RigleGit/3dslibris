#pragma once

#include "parse.h"
#include "shared/hyphenation.h"
#include "shared/text_bidi_utils.h"
#include "shared/text_layout_utils.h"

#include <string>

namespace book_xml_text_emit {

struct FlowEmitMetrics {
  int display_width;
  int base_margin_left;
  int margin_left;
  int margin_right;
  int lineheight;
  int linespacing;
  int spaceadvance;
  bool text_already_transformed;
  // Visible threshold: max_height - bottom_margin for the current screen.
  // Used to guard the LTR advance check: a candidate line at pen.y is allowed
  // if pen.y <= overflow_threshold, even if pen.y + step > overflow_threshold.
  // When zero (e.g. in tests that don't populate it), the guard is disabled
  // and the old WouldOverflow behavior is preserved.
  int overflow_threshold;
  int screen_max_height;
  int screen_bottom_margin;
  // First-line text-indent in pixels. Non-zero only for the first chardata
  // call of a paragraph (paragraph_has_content == false at build time).
  // Applied to pen.x before the first word is emitted; wrap lines are not
  // indented (they reset pen.x to margin_left, not margin_left+text_indent).
  int text_indent_px;
  // Per-reading-screen geometry, indexed by parse screen (0/1). Only valid in
  // landscape, where the two screens wrap at different widths (400 vs 320);
  // when false the fragment-start fields above apply to both screens and
  // portrait pagination stays byte-identical to the pre-landscape code.
  bool per_screen_valid;
  int screen_width_by_screen[2];
  int screen_max_height_by_screen[2];
  int screen_bottom_margin_by_screen[2];
  // Hyphenation. All zero (the default) = line breaks never split words except
  // at existing hyphens.
  // Advance of '-' in the active style; > 0 only where hyphenation is allowed
  // (not in headings, monospace or preformatted text). Measuring and drawing
  // use this same advance for the hyphen emitted at the line end.
  int hyphen_advance;
  // Consecutive hyphenated lines allowed.
  int hyphen_max_streak;
  // Shortest word (in letters) that may be split.
  int hyphen_min_word;
  // Pattern hyphenator; nullptr = only the book's own U+00AD are break points.
  const hyphenation::Hyphenator *hyphenator;
  // Widow control: when > 0, force a screen advance after this many lines of
  // the fragment were laid out on the current screen (so the next screen gets
  // at least two). force_advance_screen performs the advance.
  int widow_break_after_lines;
  void (*force_advance_screen)(parsedata_t *p, void *ctx);
  void *force_advance_ctx;
};

typedef void (*AdvancePageOnOverflowFn)(parsedata_t *p, int lineheight,
                                        void *ctx);

bool ParsedBufferEndsWithWhitespace(const parsedata_t *p);
std::string TransformUtf8ForLayout(parsedata_t *p, const char *utf8,
                                   size_t utf8_len);
// Before the first glyph or picture of a line: tells Page::Draw the block's
// right margin, when it has one.
void EmitLineRightMargin(parsedata_t *p);
void AppendParsedCodepoints(parsedata_t *p, const char *utf8, size_t utf8_len);
void AppendParsedCodepointsRaw(parsedata_t *p, const char *utf8,
                               size_t utf8_len);
void EmitBidiSegment(parsedata_t *p,
                     const std::vector<text_layout_utils::ShapedGlyph> &run,
                     size_t seg_start, size_t seg_end,
                     bool apply_text_transform = true);

// Number of lines the fragment `run` would take when flowed from a fresh line
// at the current pen, mirroring EmitFlowedShapedText (same word measure, wrap
// rule and hyphenation). `slots` is how many lines still fit on the screen;
// returns 0 without simulating when the fragment clearly cannot end up one
// line past `slots` (the only count widow control cares about).
int CountFlowedLines(const parsedata_t *p,
                     const std::vector<text_layout_utils::ShapedGlyph> &run,
                     const FlowEmitMetrics &metrics, int slots);

// Writes one fragment of text from the pen, wrapping and hyphenating it. A
// paragraph usually arrives as several fragments; paragraph_text_complete says
// that this one is all of it. `run` is `txt` already shaped.
void EmitFlowedShapedText(
    parsedata_t *p, const char *txt,
    const std::vector<text_layout_utils::ShapedGlyph> &run, bool has_rtl,
    const std::vector<text_bidi_utils::BidiRun> &bidi_runs,
    const FlowEmitMetrics &metrics,
    AdvancePageOnOverflowFn advance_page_on_overflow, void *advance_ctx);

} // namespace book_xml_text_emit
