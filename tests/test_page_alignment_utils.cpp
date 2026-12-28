#include "book/page_alignment_utils.h"
#include "book/inline_image_layout.h"
#include <vector>

#include "shared/text_token_constants.h"
#include "test_assert.h"

namespace {

enum TextStyleId {
  kTextStyleBold = 1,
  kTextStyleBoldItalic = 3,
  kTextStyleMonoBold = 6,
  kTextStyleMonoBoldItalic = 8,
};

int MeasureGlyph(uint32_t, unsigned char style, unsigned char, void *) {
  switch (style) {
  case kTextStyleBold:
  case kTextStyleBoldItalic:
  case kTextStyleMonoBold:
  case kTextStyleMonoBoldItalic:
    return 2;
  default:
    return 1;
  }
}

void TestIgnoresControlTokensAndPayloads() {
  const uint32_t buf[] = {TEXT_LINK_START, 99, 'A', TEXT_LINK_END, 'B', '\n'};
  test::ExpectEq("link markers ignored",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     MeasureGlyph, NULL),
                 2);
}

void TestTracksStyleChangesWhileMeasuring() {
  const uint32_t buf[] = {'A', TEXT_BOLD_ON, 'B', TEXT_BOLD_OFF, 'C', '\n'};
  test::ExpectEq("style markers affect width",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     MeasureGlyph, NULL),
                 4);
}

void TestStopsAtBlockTokens() {
  const uint32_t buf[] = {'A', 'B', TEXT_IMAGE, 7, 'C', '\n'};
  test::ExpectEq("image token ends line measurement",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     MeasureGlyph, NULL),
                 2);
}

// A glyph is as wide as its size; 0 is the size in force at the line's start.
int MeasureSized(uint32_t, unsigned char, unsigned char size, void *) {
  return size ? size : 10;
}

void TestWalksShareTheLetterSize() {
  const uint32_t buf[] = {'a',  ' ', TEXT_FONT_SIZE, 24, 'b', TEXT_FONT_SIZE,
                          10,   ' ', 'c',            TEXT_SOFT_WRAP, '\n'};
  const size_t n = sizeof(buf) / sizeof(buf[0]);
  test::ExpectEq("aligned width follows the size",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, n, 0, false, false, false, MeasureSized, NULL),
                 64);
  test::ExpectEq("first visual line follows the size",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, n, 0, false, false, false, 50, MeasureSized, NULL),
                 44);
  const page_alignment_utils::JustifyLineScan scan =
      page_alignment_utils::ScanJustifyLine(buf, n, 0, false, false, false,
                                            MeasureSized, NULL);
  test::ExpectEq("justify width follows the size", scan.width, 64);
  test::ExpectEq("a size change does not stop justifying", scan.justifiable,
                 true);
}

// Script letters are measured at the size they are drawn with.
void TestScriptsAreMeasuredSmaller() {
  const page_alignment_utils::LineSize text(20);
  const int small = page_alignment_utils::ScriptPixelSize(20);
  const uint32_t mid[] = {'a', TEXT_SUPERSCRIPT_ON, '1', TEXT_SUPERSCRIPT_OFF,
                          'b', '\n'};
  test::ExpectEq("superscript in the middle",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     mid, 6, 0, false, false, false, MeasureSized, NULL, text),
                 20 + small + 20);
  const uint32_t opens[] = {TEXT_SUBSCRIPT_ON, '1', TEXT_SUBSCRIPT_OFF, 'b',
                            '\n'};
  test::ExpectEq("subscript opening the line",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     opens, 5, 0, false, false, false, MeasureSized, NULL,
                     text),
                 small + 20);
  const uint32_t inside[] = {'1', TEXT_FONT_SIZE, 30, '2',
                             TEXT_SUPERSCRIPT_OFF, 'b', '\n'};
  test::ExpectEq("line starting inside, size changed in the script",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     inside, 7, 0, false, false, false, MeasureSized, NULL,
                     page_alignment_utils::LineSize(20, true)),
                 small + page_alignment_utils::ScriptPixelSize(30) + 30);
}

// The end of a script or of a link does not end the line it is on.
void TestClosingTokensDoNotEndTheLine() {
  const uint32_t closers[] = {TEXT_SUPERSCRIPT_OFF, TEXT_SUBSCRIPT_OFF,
                              TEXT_UNDERLINE_OFF,   TEXT_STRIKETHROUGH_OFF,
                              TEXT_OVERLINE_OFF,    TEXT_PRE_OFF,
                              TEXT_LINK_END,        TEXT_SOFT_WRAP};
  for (const uint32_t closer : closers) {
    const uint32_t buf[] = {'a', closer, 'b', '\n'};
    test::ExpectEq("width runs past a closing token",
                   page_alignment_utils::MeasureAlignedLineWidth(
                       buf, 4, 0, false, false, false, MeasureGlyph, NULL),
                   2);
  }
}

void TestFontSizeTokenIsNotAGlyph() {
  const uint32_t buf[] = {'A', TEXT_FONT_SIZE, 24, ' ', 'B', '\n'};
  test::ExpectEq("font-size token not measured",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     MeasureGlyph, NULL),
                 3);
}

void TestColorTokensAreSkippedWithPayload() {
  const uint32_t buf[] = {'A', TEXT_COLOR, TEXT_COLOR_FLAG | 0x634182, 'B',
                          TEXT_BG_COLOR, TEXT_COLOR_FLAG | 0x000000, ' ',
                          TEXT_COLOR, 0, '\n'};
  test::ExpectEq("colour tokens and payloads not measured",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     MeasureGlyph, NULL),
                 3);
}

void TestIgnoresLineStartXTokenAndPayload() {
  const uint32_t buf[] = {TEXT_LINE_START_X, 48, 'A', 'B', '\n'};
  test::ExpectEq("line-start-x token ignored",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     MeasureGlyph, NULL),
                 2);
}

void TestVisualLineWidthFitsCompletely() {
  // "AB" = 2px; available = 10; no clamping needed
  const uint32_t buf[] = {'A', 'B', '\n'};
  test::ExpectEq("short line returned unchanged",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     10, MeasureGlyph, NULL),
                 2);
}

void TestVisualLineWidthBreaksAtWordBoundary() {
  // "AAA BBB" where each char = 1px, available = 5
  // "AAA " = 4px fits; adding 'B' (5th char of "BBB") -> "AAA B" = 5px fits;
  // adding second 'B' = 6px > 5 -> break before "BBB" at last space boundary
  // last_word_end_width recorded when space seen = 3 (width of "AAA")
  const uint32_t buf[] = {'A','A','A',' ','B','B','B','\n'};
  test::ExpectEq("breaks at word boundary on overflow",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     5, MeasureGlyph, NULL),
                 3);
}

void TestVisualLineWidthNoWordBoundaryHardBreak() {
  // Single long word "AAAA" = 4px, available = 3; no space → hard break
  const uint32_t buf[] = {'A','A','A','A','\n'};
  test::ExpectEq("hard break when no word boundary",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     3, MeasureGlyph, NULL),
                 3);
}

void TestVisualLineWidthSpaceAtOverflowEdge() {
  // "AA " = 3px, available = 3; space is the overflowing char itself
  const uint32_t buf[] = {'A','A',' ','B','\n'};
  test::ExpectEq("trailing space at overflow returns pre-space width",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     3, MeasureGlyph, NULL),
                 2);
}

void TestVisualLineWidthTracksStyleChanges() {
  // 'A'=1px, BOLD_ON, 'B'=2px, BOLD_OFF, ' '=1px, 'C'=1px; available=4
  // "AB " = 1+2+1=4px; 'C' would be 5 -> break before 'C' at space boundary
  // last_word_end_width = 3 ("AB" before space)
  const uint32_t buf[] = {'A', TEXT_BOLD_ON, 'B', TEXT_BOLD_OFF, ' ', 'C', '\n'};
  test::ExpectEq("style changes tracked in visual line measurement",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     4, MeasureGlyph, NULL),
                 3);
}

void TestVisualLineWidthStopsAtParagraphAlignToken() {
  // Simulates the suppressed-newline case: measurement starts at 'A' (the
  // current glyph, mirroring the renderer's i-1 after i++) and hits a
  // paragraph boundary token mid-line. The scan must stop at the token and
  // return only the width of the glyphs seen so far.
  const uint32_t buf[] = {'A', 'A', TEXT_PARAGRAPH_CENTER, 'B', 'B', '\n'};
  test::ExpectEq("paragraph-align token stops visual line measurement",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     10, MeasureGlyph, NULL),
                 2);
}

void TestVisualLineWidthSkipsControlTokens() {
  const uint32_t buf[] = {TEXT_LINK_START, 99, 'A', TEXT_LINK_END, 'B', '\n'};
  test::ExpectEq("visual line: link markers ignored",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     10, MeasureGlyph, NULL),
                 2);
}

void TestVisualLineWidthMultipleWordBoundaries() {
  // "A B C D" each 1px, spaces 1px; available = 5
  // "A " = 2, "A B " = 4, "A B C" = 5, "A B C " = 6 > 5
  // last_word_end_width at second space = 3 ("A B" before second space)
  // then 'C' fits (4), third space overflows (5 exact = fits), 'D' overflows at 6
  // Actually let's trace carefully:
  // scan 'A'=1: line=1, no overflow
  // scan ' '=1: last_word_end=1, line=2
  // scan 'B'=1: line=3, no overflow
  // scan ' '=1: last_word_end=3, line=4
  // scan 'C'=1: line=5, no overflow (5 <= 5)
  // scan ' '=1: last_word_end=5, line=6 > 5 → overflow at space → return 5
  const uint32_t buf[] = {'A',' ','B',' ','C',' ','D','\n'};
  test::ExpectEq("last word boundary before overflow used",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     5, MeasureGlyph, NULL),
                 5);
}

void TestBandImageAlignUsesExplicitModeFirst() {
  test::ExpectEq("explicit right align kept",
                 page_alignment_utils::ResolveBandImageAlignMode(2, 0), 2);
  test::ExpectEq("explicit left align kept",
                 page_alignment_utils::ResolveBandImageAlignMode(1, 2), 1);
}

void TestBandImageAlignUsesParagraphRight() {
  test::ExpectEq("paragraph right aligns band image",
                 page_alignment_utils::ResolveBandImageAlignMode(0, 2), 2);
}

void TestRightAlignIgnoresPublisherMarginStart() {
  test::ExpectEq("right align reaches base right edge",
                 page_alignment_utils::ComputeAlignedLineStartX(
                     10, 10, 30, 240, 40, 2),
                 190);
}

void TestCenterAlignIgnoresPublisherMarginStart() {
  test::ExpectEq("center align uses base content box",
                 page_alignment_utils::ComputeAlignedLineStartX(
                     10, 10, 30, 240, 40, 1),
                 100);
}

using page_alignment_utils::JustifyLineScan;

JustifyLineScan Scan(const uint32_t *buf, size_t n, bool bold = false) {
  return page_alignment_utils::ScanJustifyLine(buf, n, 0, bold, false, false,
                                               MeasureGlyph, NULL);
}

void TestJustifyScanCountsGapsAndIgnoresTrailingSpace() {
  // "ab cd " + soft wrap: two words, one gap, trailing space not counted.
  const uint32_t buf[] = {'a', 'b', ' ', 'c', 'd', ' ', TEXT_SOFT_WRAP, '\n'};
  const JustifyLineScan scan = Scan(buf, sizeof(buf) / sizeof(buf[0]));
  test::ExpectTrue("soft wrapped line is justifiable", scan.justifiable);
  test::ExpectEq("width excludes trailing space", scan.width, 5);
  test::ExpectEq("one inter-word gap", scan.gaps, 1);
}

void TestJustifyScanSkipsLastLineAndBr() {
  const uint32_t last[] = {'a', ' ', 'b', '\n'};
  test::ExpectFalse("hard newline (last line or <br>) is not justified",
                    Scan(last, sizeof(last) / sizeof(last[0])).justifiable);
  const uint32_t end_of_buffer[] = {'a', ' ', 'b', TEXT_SOFT_WRAP};
  test::ExpectFalse("line without its newline is not justified",
                    Scan(end_of_buffer, 4).justifiable);
  const uint32_t one_word[] = {'a', 'b', TEXT_SOFT_WRAP, '\n'};
  test::ExpectFalse("a single word has no gap to widen",
                    Scan(one_word, 4).justifiable);
}

void TestJustifyScanRejectsUnsafeLines() {
  const uint32_t image[] = {'a', ' ', TEXT_IMAGE, 7, ' ', 'b', TEXT_SOFT_WRAP, '\n'};
  test::ExpectFalse("inline image disables justification",
                    Scan(image, sizeof(image) / sizeof(image[0])).justifiable);
  const uint32_t pre[] = {'a', ' ', TEXT_PRE_ON, 'b', TEXT_SOFT_WRAP, '\n'};
  test::ExpectFalse("preformatted text disables justification",
                    Scan(pre, sizeof(pre) / sizeof(pre[0])).justifiable);
  const uint32_t rtl[] = {TEXT_RTL_LINE_PX, 9, 'a', ' ', 'b', TEXT_SOFT_WRAP, '\n'};
  test::ExpectFalse("RTL line disables justification",
                    Scan(rtl, sizeof(rtl) / sizeof(rtl[0])).justifiable);
}

void TestJustifyScanSkipsColorTokens() {
  const uint32_t wrapped[] = {'a', ' ', TEXT_COLOR, TEXT_COLOR_FLAG | 0x7bbcb1,
                              'b', TEXT_BG_COLOR, 0, ' ', 'c', TEXT_SOFT_WRAP, '\n'};
  const JustifyLineScan scan = Scan(wrapped, sizeof(wrapped) / sizeof(wrapped[0]));
  test::ExpectTrue("colour tokens keep a line justifiable", scan.justifiable);
  test::ExpectEq("colour payload adds no gaps", (int)scan.gaps, 2);
}

void TestJustifyScanTracksStyleAndLinks() {
  const uint32_t buf[] = {TEXT_LINK_START, 5, 'a', TEXT_LINK_END, ' ',
                          TEXT_BOLD_ON, 'b', TEXT_BOLD_OFF, TEXT_SOFT_WRAP, '\n'};
  const JustifyLineScan scan = Scan(buf, sizeof(buf) / sizeof(buf[0]));
  test::ExpectTrue("links and styles keep the line justifiable", scan.justifiable);
  test::ExpectEq("bold glyph counted at its own width", scan.width, 1 + 1 + 2);
}

void TestJustifySpacingDistribution() {
  int base = -1, rem = -1;
  test::ExpectTrue("extra pixels are distributed",
                   page_alignment_utils::ComputeJustifySpacing(100, 108, 3, 0, &base, &rem));
  test::ExpectEq("base per gap", base, 2);
  test::ExpectEq("remainder goes to the first gaps", rem, 2);
  test::ExpectFalse("exact fit changes nothing",
                    page_alignment_utils::ComputeJustifySpacing(100, 100, 3, 0, &base, &rem));
  test::ExpectEq("no base when unchanged", base, 0);
  test::ExpectFalse("overflowing line is left alone",
                    page_alignment_utils::ComputeJustifySpacing(110, 100, 3, 0, &base, &rem));
  test::ExpectFalse("zero gaps cannot be distributed",
                    page_alignment_utils::ComputeJustifySpacing(50, 100, 0, 0, &base, &rem));
  test::ExpectFalse("a stretch above the cap is refused",
                    page_alignment_utils::ComputeJustifySpacing(50, 100, 2, 10, &base, &rem));
  test::ExpectTrue("a stretch at the cap is allowed",
                   page_alignment_utils::ComputeJustifySpacing(50, 70, 2, 10, &base, &rem));
  test::ExpectEq("cap boundary base", base, 10);
}

void TestLastLineAndForcedBreakAreNotJustifiable() {
  // Paragraph end and <br> close the line with a hard '\n' (no soft wrap).
  const uint32_t last[] = {'a', ' ', 'b', '\n'};
  test::ExpectFalse("last paragraph line is never stretched",
                    Scan(last, sizeof(last) / sizeof(last[0])).justifiable);
  const uint32_t wrapped[] = {'a', ' ', 'b', TEXT_SOFT_WRAP, '\n'};
  test::ExpectTrue("a layout-wrapped line is stretched",
                   Scan(wrapped, sizeof(wrapped) / sizeof(wrapped[0])).justifiable);
  // A hyphenated line ends in '-' then the soft wrap.
  const uint32_t hyph[] = {'a', ' ', 'b', 'c', '-', TEXT_SOFT_WRAP, '\n'};
  test::ExpectTrue("a hyphenated line is stretched",
                   Scan(hyph, sizeof(hyph) / sizeof(hyph[0])).justifiable);
}

void TestMeasureStopsAtJustifyMarker() {
  const uint32_t buf[] = {'A', 'A', TEXT_PARAGRAPH_JUSTIFY, 'B', '\n'};
  test::ExpectEq("justify marker is a paragraph boundary",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, sizeof(buf) / sizeof(buf[0]), 0, false, false, false,
                     MeasureGlyph, NULL),
                 2);
  const uint32_t soft[] = {'A', ' ', 'B', TEXT_SOFT_WRAP, '\n'};
  test::ExpectEq("soft wrap marker has no width",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     soft, sizeof(soft) / sizeof(soft[0]), 0, false, false, false,
                     MeasureGlyph, NULL),
                 3);
}

} // namespace

void TestHashIsAnOrdinaryGlyph() {
  const uint32_t buf[] = {'N', '#', '1', '2', '\n'};
  const size_t n = sizeof(buf) / sizeof(buf[0]);
  test::ExpectEq("hash and the digit after it count towards centring",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, n, 0, false, false, false, MeasureGlyph, NULL),
                 4);
  test::ExpectEq("hash counts in the first visual line",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, n, 0, false, false, false, 100, MeasureGlyph, NULL),
                 4);
}

// A picture in the line is part of its width; one on rows of its own ends it.
void TestLineWidthCountsInlinePictures() {
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_INLINE;
  plan.draw_width = 40;
  uint32_t picture[INLINE_IMAGE_TOKEN_WORDS];
  EncodeInlineImageTokens(plan, 0, 7, picture);
  std::vector<uint32_t> buf = {'A'};
  buf.insert(buf.end(), picture, picture + INLINE_IMAGE_TOKEN_WORDS);
  const auto measure = [&buf]() {
    return page_alignment_utils::MeasureAlignedLineWidth(
        buf.data(), buf.size(), 0, false, false, false, MeasureGlyph, NULL);
  };
  const int letter = MeasureGlyph('A', 0, 0, NULL);
  const int gap = MeasureGlyph(' ', 0, 0, NULL);
  test::ExpectEq("text then picture", measure(), letter + 40);
  buf.insert(buf.end(), picture, picture + INLINE_IMAGE_TOKEN_WORDS);
  buf.push_back('B');
  test::ExpectEq("two pictures and text", measure(),
                 letter + 40 + gap + 40 + gap + letter);
  plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  EncodeInlineImageTokens(plan, 0, 7, picture);
  buf.assign(1, 'A');
  buf.insert(buf.end(), picture, picture + INLINE_IMAGE_TOKEN_WORDS);
  test::ExpectEq("a band ends the line", measure(), letter);
}

void TestIgnoresStyleArgumentAndScreenBreakTokens() {
  const uint32_t buf[] = {TEXT_SCREEN_BREAK, 'A', TEXT_UNDERLINE_STYLE, 'z',
                          'B', TEXT_SCREEN_BREAK, 'C', '\n'};
  const size_t n = sizeof(buf) / sizeof(buf[0]);
  test::ExpectEq("style argument and screen break are not glyphs",
                 page_alignment_utils::MeasureAlignedLineWidth(
                     buf, n, 0, false, false, false, MeasureGlyph, NULL),
                 2);
  test::ExpectEq("style argument and screen break are not glyphs (visual line)",
                 page_alignment_utils::MeasureFirstVisualLineWidth(
                     buf, n, 0, false, false, false, 100, MeasureGlyph, NULL),
                 2);
}

int main() {
  TestHashIsAnOrdinaryGlyph();
  TestIgnoresStyleArgumentAndScreenBreakTokens();
  TestLineWidthCountsInlinePictures();
  TestJustifyScanCountsGapsAndIgnoresTrailingSpace();
  TestJustifyScanSkipsLastLineAndBr();
  TestJustifyScanRejectsUnsafeLines();
  TestJustifyScanTracksStyleAndLinks();
  TestColorTokensAreSkippedWithPayload();
  TestJustifyScanSkipsColorTokens();
  TestJustifySpacingDistribution();
  TestLastLineAndForcedBreakAreNotJustifiable();
  TestMeasureStopsAtJustifyMarker();
  TestIgnoresControlTokensAndPayloads();
  TestTracksStyleChangesWhileMeasuring();
  TestStopsAtBlockTokens();
  TestFontSizeTokenIsNotAGlyph();
  TestWalksShareTheLetterSize();
  TestScriptsAreMeasuredSmaller();
  TestClosingTokensDoNotEndTheLine();
  TestIgnoresLineStartXTokenAndPayload();
  TestVisualLineWidthFitsCompletely();
  TestVisualLineWidthBreaksAtWordBoundary();
  TestVisualLineWidthNoWordBoundaryHardBreak();
  TestVisualLineWidthSpaceAtOverflowEdge();
  TestVisualLineWidthTracksStyleChanges();
  TestVisualLineWidthStopsAtParagraphAlignToken();
  TestVisualLineWidthSkipsControlTokens();
  TestVisualLineWidthMultipleWordBoundaries();
  TestBandImageAlignUsesExplicitModeFirst();
  TestBandImageAlignUsesParagraphRight();
  TestRightAlignIgnoresPublisherMarginStart();
  TestCenterAlignIgnoresPublisherMarginStart();
  return 0;
}
