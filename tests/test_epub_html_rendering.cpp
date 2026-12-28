#include "book/book.h"
#include "book/book_context.h"
#include "book/book_xml.h"
#include "book/book_xml_block_handler.h"
#include "book/book_xml_flow_emission.h"
#include "book/book_xml_image_handler.h"
#include "book/book_xml_screen_advance.h"
#include "book/book_xml_text_emit.h"
#include "book/page.h"
#include "book_inline_image_stub_test_api.h"
#include "formats/common/page_text_extract_utils.h"
#include "formats/common/xml_parse_utils.h"
#include "formats/epub/epub_stylesheet_utils.h"
#include "shared/text_token_utils.h"
#include "reader/footnote_utils.h"
#include "parse.h"
#include "shared/text_token_constants.h"
#include "shared/screen_dimensions.h"
#include "shared/text_render_layout_utils.h"
#include "ui/text.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <map>
#include <algorithm>
#include <vector>

namespace {

static int g_pass = 0;
static int g_fail = 0;

[[noreturn]] void Fail(const char *label, const char *reason) {
  fprintf(stderr, "FAIL %s: %s\n", label, reason);
  g_fail++;
  std::exit(1);
}

void ExpectTrue(const char *label, bool v) {
  if (!v) Fail(label, "expected true");
  g_pass++;
}

void ExpectFalse(const char *label, bool v) {
  if (v) Fail(label, "expected false");
  g_pass++;
}

void ExpectIntEq(const char *label, int actual, int expected) {
  if (actual != expected) {
    fprintf(stderr, "FAIL %s: expected %d got %d\n", label, expected, actual);
    g_fail++;
    std::exit(1);
  }
  g_pass++;
}

bool BufContains(const u32 *buf, int len, u32 value) {
  for (int i = 0; i < len; i++)
    if (buf[i] == value)
      return true;
  return false;
}

int CountBufValue(const u32 *buf, int len, u32 value) {
  int count = 0;
  for (int i = 0; i < len; i++)
    if (buf[i] == value)
      count++;
  return count;
}

int LineStartXBefore(const u32 *buf, int len, u32 codepoint) {
  int last_x = -1;
  for (int i = 0; i < len; ++i) {
    if (buf[i] == TEXT_LINE_START_X && i + 1 < len) {
      last_x = (int)buf[++i];
    } else if (buf[i] == codepoint) {
      return last_x;
    }
  }
  return -1;
}

std::string ExtractVisibleAsciiFromPages(Book &book) {
  std::string out;
  for (int page_index = 0; page_index < book.GetPageCount(); page_index++) {
    Page *page = book.GetPage(page_index);
    if (!page)
      continue;
    const u32 *buf = page->GetBuffer();
    const int len = page->GetLength();
    for (int i = 0; i < len; i++) {
      const u32 c = buf[i];
      if (c == TEXT_IMAGE_PLAN) {
        i += 3;
        continue;
      }
      if (c == TEXT_LINE_START_X || c == TEXT_RTL_LINE_PX ||
          c == TEXT_FONT_SIZE || c == TEXT_LINK_START ||
          c == TEXT_IMAGE) {
        i++;
        continue;
      }
      if (c == TEXT_PARAGRAPH_RTL || c == TEXT_PARAGRAPH_LTR ||
          c == TEXT_PARAGRAPH_LEFT || c == TEXT_PARAGRAPH_CENTER ||
          c == TEXT_PARAGRAPH_RIGHT || c == TEXT_SCREEN_BREAK ||
          c == TEXT_BOLD_ON || c == TEXT_BOLD_OFF ||
          c == TEXT_ITALIC_ON || c == TEXT_ITALIC_OFF ||
          c == TEXT_UNDERLINE_ON || c == TEXT_UNDERLINE_OFF ||
          c == TEXT_PRE_ON || c == TEXT_PRE_OFF ||
          c == TEXT_MONO_ON || c == TEXT_MONO_OFF ||
          c == TEXT_LINK_END || c == TEXT_IMAGE_CONTEXT_DEFAULT ||
          c == TEXT_IMAGE_LEADING_PARAGRAPH ||
          c == TEXT_IMAGE_FIGURE_WITH_CAPTION) {
        continue;
      }
      if (c >= 32 && c < 127)
        out.push_back((char)c);
    }
  }
  return out;
}

int TestMeasureCodepoint(uint32_t codepoint, void *) {
  return codepoint == ' ' ? 4 : 7;
}

struct TestCtx {
  Text text;
  BookContext ctx;
  unsigned char paragraph_spacing;
  unsigned char paragraph_indent;
  bool publisher_text_indent;
  bool publisher_block_margins;
  bool publisher_horizontal_margins;
  int text_align_mode = 0;

  TestCtx() {
    ctx.text = &text;
    ctx.prefs = nullptr;
    ctx.status_reporter = nullptr;
    paragraph_spacing = 1;
    paragraph_indent = 0;
    publisher_text_indent = true;
    publisher_block_margins = true;
    publisher_horizontal_margins = true;
    ctx.paragraph_spacing = &paragraph_spacing;
    ctx.paragraph_indent = &paragraph_indent;
    ctx.publisher_text_indent = &publisher_text_indent;
    ctx.publisher_block_margins = &publisher_block_margins;
    ctx.publisher_horizontal_margins = &publisher_horizontal_margins;
    ctx.text_align_mode = &text_align_mode;
    ctx.orientation = nullptr;
    ctx.draw_background = nullptr;
    ctx.draw_background_user_data = nullptr;
    ctx.draw_top_background = nullptr;
    ctx.draw_top_background_user_data = nullptr;
  }
};

parsedata_t MakeParseData(TestCtx &tc, Book &book) {
  parsedata_t p{};
  parse_init(&p);
  p.ts = tc.ctx.text;
  p.book = &book;
  p.base_font_size_px = 14;
  p.pen.y = 10;
  return p;
}

xml_parse_utils::XmlParserOptions MakeXmlOpts(parsedata_t *p) {
  xml_parse_utils::XmlParserOptions opts;
  opts.start_element = xml::book::start;
  opts.end_element = xml::book::end;
  opts.character_data = xml::book::chardata;
  opts.user_data = p;
  return opts;
}

// </body> flushes p.buf into a new Page via book.AppendPage().
// Inspect that page's buffer for the presence/absence of tokens.

void TestRubyAnnotationEmitsBrackets() {
  // <rt> handler emits '(' before annotation text and ')' after, at 75% size.
  // Verify that both parens and a TEXT_FONT_SIZE token appear in page output.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  xml_parse_utils::XmlParserOptions opts = MakeXmlOpts(&p);

  const std::string html =
      "<html><body><ruby>Base<rt>rt</rt></ruby></body></html>";
  xml_parse_utils::XmlParseResult r = xml_parse_utils::ParseXmlString(html, opts);
  ExpectTrue("ruby: parse ok", r.ok);
  ExpectTrue("ruby: page produced", book.GetPageCount() > 0);

  const u32 *buf = book.GetPage(0)->GetBuffer();
  const int len = book.GetPage(0)->GetLength();
  ExpectTrue("ruby: open paren in output", BufContains(buf, len, '('));
  ExpectTrue("ruby: close paren in output", BufContains(buf, len, ')'));
  ExpectTrue("ruby: font-size token emitted", BufContains(buf, len, TEXT_FONT_SIZE));
}

void TestNestedTablePreservesOuterCells() {
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  const std::string html =
      "<html><body><table><tr><td>OUTERBEFORE"
      "<table><tr><td>INNERONE<script>SCRIPTLEAK</script>"
      "<style>STYLELEAK</style></td><td>INNERTWO</td></tr></table>"
      "OUTERAFTER</td><td>SIBLING</td></tr></table><p>TAIL</p>"
      "</body></html>";
  const auto result = xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  ExpectTrue("nested table parses", result.ok);
  const std::string text = ExtractVisibleAsciiFromPages(book);
  size_t cursor = 0;
  for (const char *word : {"OUTERBEFORE", "INNERONE", "INNERTWO",
                           "OUTERAFTER", "SIBLING", "TAIL"}) {
    cursor = text.find(word, cursor);
    ExpectTrue("nested table retains outer and inner text in order",
               cursor != std::string::npos);
    cursor += strlen(word);
  }
  ExpectTrue("nested scripts remain hidden", text.find("SCRIPTLEAK") == std::string::npos);
  ExpectTrue("nested styles remain hidden", text.find("STYLELEAK") == std::string::npos);
}

void TestMetadataCallbacksPreserveTitleAndStack() {
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  auto opts = MakeXmlOpts(&p);
  opts.start_element = xml::book::metadata::start;
  opts.end_element = xml::book::metadata::end;
  opts.character_data = xml::book::metadata::chardata;
  const auto result = xml_parse_utils::ParseXmlString(
      "<html><head><meta/><title>Alpha&amp;Beta</title></head><body/></html>", opts);
  ExpectTrue("metadata XML parses", result.ok);
  ExpectTrue("metadata title accumulates split bounded callbacks",
             std::string(book.GetTitle()) == "Alpha&Beta");
  ExpectIntEq("metadata stack is balanced", p.stacksize, 0);
}

void TestTableImgSuppressed() {
  // Before the fix, <img> inside <td> appended "[image]" to the cell text
  // buffer, which then appeared as literal text in the page output. After the
  // fix, table cell images are silently suppressed.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  xml_parse_utils::XmlParserOptions opts = MakeXmlOpts(&p);

  const std::string html =
      "<html><body>"
      "<table><tr><td><img src=\"cover.png\"/></td></tr></table>"
      "</body></html>";
  xml_parse_utils::XmlParseResult r = xml_parse_utils::ParseXmlString(html, opts);
  ExpectTrue("table-img: parse ok", r.ok);

  if (book.GetPageCount() > 0) {
    const u32 *buf = book.GetPage(0)->GetBuffer();
    const int len = book.GetPage(0)->GetLength();
    ExpectFalse("table-img: no '[' in page output", BufContains(buf, len, '['));
  }
  // Also check any residual in p.buf (should be empty after </body> flush).
  ExpectFalse("table-img: no '[' in residual buf", BufContains(p.buf, p.buflen, '['));
}

void TestHiddenElementsDoNotEmitLayoutTokens() {
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  xml_parse_utils::XmlParserOptions opts = MakeXmlOpts(&p);

  const std::string html =
      "<html><body>"
      "<div style=\"display:block\">"
      "<h1 class=\"visually-hidden\">QZX</h1>"
      "<p style=\"display:none\">QZX</p>"
      "<div style=\"position:absolute;width:1px;height:1px;"
      "clip-path:inset(100%);overflow:hidden\">QZX</div>"
      "</div>"
      "<p>Visible description</p>"
      "</body></html>";
  xml_parse_utils::XmlParseResult r = xml_parse_utils::ParseXmlString(html, opts);
  ExpectTrue("hidden-elements: parse ok", r.ok);
  ExpectTrue("hidden-elements: page produced", book.GetPageCount() > 0);

  const u32 *buf = book.GetPage(0)->GetBuffer();
  const int len = book.GetPage(0)->GetLength();
  ExpectFalse("hidden-elements: no hidden Q emitted", BufContains(buf, len, 'Q'));
  ExpectFalse("hidden-elements: no hidden Z emitted", BufContains(buf, len, 'Z'));
  ExpectFalse("hidden-elements: no hidden X emitted", BufContains(buf, len, 'X'));
  ExpectFalse("hidden-elements: no heading bold emitted",
              BufContains(buf, len, TEXT_BOLD_ON));
  ExpectFalse("hidden-elements: no heading font-size emitted",
              BufContains(buf, len, TEXT_FONT_SIZE));
  ExpectTrue("hidden-elements: visible text remains", BufContains(buf, len, 'V'));
}

void TestUserParagraphSpacingAddsExtraBlankLines() {
  TestCtx tc;
  tc.paragraph_spacing = 2;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  xml_parse_utils::XmlParserOptions opts = MakeXmlOpts(&p);

  const std::string html =
      "<html><body><p>First paragraph.</p><p>Second paragraph.</p></body></html>";
  xml_parse_utils::XmlParseResult r = xml_parse_utils::ParseXmlString(html, opts);
  ExpectTrue("paragraph-spacing: parse ok", r.ok);
  ExpectTrue("paragraph-spacing: page produced", book.GetPageCount() > 0);

  const u32 *buf = book.GetPage(0)->GetBuffer();
  const int len = book.GetPage(0)->GetLength();
  ExpectTrue("paragraph-spacing: extra blank lines emitted",
             CountBufValue(buf, len, '\n') >= 3);
}

void TestSemanticPageBreakVisibility() {
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  const std::string html =
      "<html><body><p>BEFORE"
      "<span aria-hidden=\"true\" epub:type=\"pagebreak\"><b>HIDDENONE</b></span>"
      "<span aria-hidden=\"TRUE\" epub:type=\"footnote pagebreak\">HIDDENTWO</span>"
      "<span aria-hidden=\"yes\" role=\"doc-pagebreak\">HIDDENTHREE</span>"
      "<span epub:type=\"pagebreak\" role=\"doc-pagebreak\">VISIBLEBREAK</span>"
      "<span aria-hidden=\"true\" id=\"other\">HIDDENUNRELATED</span>"
      "<span aria-hidden=\"false\" epub:type=\"pagebreak\">VISIBLEFALSE</span>"
      "AFTER</p></body></html>";
  ExpectTrue("semantic pagebreak XML parses",
             xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
  ExpectTrue("semantic pagebreak produces page", book.GetPageCount() > 0);
  const std::string visible = ExtractVisibleAsciiFromPages(book);
  ExpectTrue("cosmetic pagebreak text is suppressed", visible.find("HIDDEN") == std::string::npos);
  ExpectTrue("visible semantic pagebreak stays readable", visible.find("VISIBLEBREAK") != std::string::npos);
  ExpectTrue("false aria-hidden semantic break stays readable", visible.find("VISIBLEFALSE") != std::string::npos);
  ExpectTrue("text before and after pagebreak remains", visible.find("BEFORE") != std::string::npos && visible.find("AFTER") != std::string::npos);
  for (int i = 0; i < book.GetPageCount(); ++i) {
    Page *page = book.GetPage(i);
    ExpectFalse("hidden pagebreak nested formatting cannot leak", BufContains(page->GetBuffer(), page->GetLength(), TEXT_BOLD_ON));
  }
}

int BlockParagraphLinefeeds(const char *tag, unsigned char spacing) {
  TestCtx tc;
  tc.paragraph_spacing = spacing;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  const std::string html = std::string("<html><body><") + tag +
      "><p>FIRST</p><p>SECOND</p></" + tag + "></body></html>";
  ExpectTrue("block paragraph XML parses", xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
  const std::string visible = ExtractVisibleAsciiFromPages(book);
  ExpectTrue("both block paragraphs remain readable", visible.find("FIRST") != std::string::npos && visible.find("SECOND") != std::string::npos);
  int linefeeds = 0;
  for (int i = 0; i < book.GetPageCount(); ++i) {
    Page *page = book.GetPage(i);
    linefeeds += CountBufValue(page->GetBuffer(), page->GetLength(), '\n');
  }
  ExpectTrue("block paragraphs remain separate lines", linefeeds > 0);
  return linefeeds;
}

void TestTightBlocksSuppressUserParagraphGap() {
  const char *tight[] = {"blockquote", "dd"};
  for (size_t i = 0; i < sizeof(tight) / sizeof(tight[0]); ++i) {
    const int normal = BlockParagraphLinefeeds(tight[i], 0);
    const int wide = BlockParagraphLinefeeds(tight[i], 3);
    ExpectIntEq("quote/definition spacing ignores extra reader paragraph gap", wide, normal);
  }
  const int aside_normal = BlockParagraphLinefeeds("aside", 0);
  const int aside_wide = BlockParagraphLinefeeds("aside", 3);
  ExpectTrue("aside paragraphs retain extra reader paragraph gap", aside_wide > aside_normal);
}

void TestUserParagraphSpacingSurvivesZeroPublisherMargin() {
  TestCtx tc;
  tc.paragraph_spacing = 2;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  xml_parse_utils::XmlParserOptions opts = MakeXmlOpts(&p);

  const std::string html =
      "<html><head><style>p{margin-bottom:0}</style></head><body>"
      "<p>First paragraph.</p><p>Second paragraph.</p></body></html>";
  xml_parse_utils::XmlParseResult r = xml_parse_utils::ParseXmlString(html, opts);
  ExpectTrue("paragraph-spacing-zero-margin: parse ok", r.ok);
  ExpectTrue("paragraph-spacing-zero-margin: page produced",
             book.GetPageCount() > 0);

  const u32 *buf = book.GetPage(0)->GetBuffer();
  const int len = book.GetPage(0)->GetLength();
  ExpectTrue("paragraph-spacing-zero-margin: user spacing survives CSS zero",
             CountBufValue(buf, len, '\n') >= 3);
}

void TestBlockIndentSurvivesPageOverflow() {
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  p.screen = 1;
  p.pen.y = 390;
  p.pen.x = tc.text.margin.left + 80;
  p.current_screen_has_drawable_content = true;
  parse_set_current_block_margins(&p, 36, 0);
  parse_append_page_byte(&p, 'x');
  p.linebegan = true;

  FlowEmissionFns fns{};
  fns.advance_screen = [](parsedata_t *pd) {
    book_xml_screen_advance::AdvanceParsedScreen(pd);
  };
  fns.advance_page_overflow = [](parsedata_t *pd, int lh) {
    book_xml_screen_advance::AdvanceParsedPageOnOverflow(pd, lh);
  };
  fns.flush_pending_block = [](parsedata_t *pd, const char *tag) {
    book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(pd, tag);
  };

  book_xml_flow_emission::EmitFlowedFragmentRaw(
      &p, "Indented continuation line", 26, fns);

  ExpectTrue("block-overflow: previous page produced", book.GetPageCount() > 0);
  ExpectTrue("block-overflow: residual buffer contains line-start marker",
             p.buflen >= 2 && p.buf[0] == TEXT_LINE_START_X);
  ExpectTrue("block-overflow: new page starts at block margin",
             p.buflen >= 2 && p.buf[1] > (u32)tc.text.margin.left);
}

void TestFontSizeRestoreClearsSuppressOnlyFlag() {
  // Rule: pending.suppress_only set inside a font-size scope
  // (e.g. from a zero-margin image container inside a 200%-font <div>) must
  // NOT propagate past the scope boundary.  After restore_font_size_px fires
  // the flag should be false so the following block element does not
  // incorrectly inherit the suppress signal and emit an extra blank line.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  const u8 base_px = 14;
  const u8 inflated_px = 28;

  // Set font to 200% (inside the large-container div).
  tc.text.SetPixelSize(inflated_px);

  // Simulate the suppress_only flag being set by a zero-margin image paragraph
  // that closed while inside the font-size scope.
  p.pending.suppress_only = true;
  p.pending.from_css = true;
  p.pending.blank_lines = 0;

  // Push stack entry for the open <div style="font-size:200%">.
  parse_push(&p, TAG_DIV);
  p.elements[(u8)(p.stacksize - 1)].font_size_restore = base_px;

  // Close the div — font restore fires and must clear suppress_only.
  xml::book::end(&p, "div");

  ExpectTrue("font-restore-clears-suppress: font restored",
             (int)tc.text.GetPixelSize() == (int)base_px);
  ExpectFalse("font-restore-clears-suppress: suppress_only cleared",
              p.pending.suppress_only);
}

void TestFontSizeRestoreAdjustsPenYAfterBlockImageOverflow() {
  // Rule: when a font-size element is closed (e.g. </div> with font-size:200%)
  // while pen.y sits at the top of a freshly advanced screen — meaning
  // advance_page_overflow fired during a block image inside the element — the
  // parser must correct pen.y from (margin.top + inflated_lh) down to
  // (margin.top + restored_lh).  Without the fix pen.y stays too high,
  // causing subsequent spacing decisions to underestimate available space.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  const u8 base_px = 14;
  const u8 inflated_px = 28; // 200% of 14
  const int top = tc.text.margin.top; // 10 (from Text stub)

  // Simulate the state left by advance_page_overflow during a BAND image
  // inside a font-size:200% container: font is inflated, pen.y lands at
  // margin.top + inflated lineheight, and the line has not started yet.
  tc.text.SetPixelSize(inflated_px);
  p.pen.y = top + (int)tc.text.GetHeight(); // 10 + 28 = 38
  p.linebegan = false;
  p.current_screen_has_drawable_content = false;

  // Push a stack entry representing the open <div style="font-size:200%">.
  // Record the pre-change pixel size so endElement knows what to restore.
  parse_push(&p, TAG_DIV);
  p.elements[(u8)(p.stacksize - 1)].font_size_restore = base_px;

  // Fire the end element for </div>.  This triggers font-size restore and,
  // with the fix, the pen.y correction.
  xml::book::end(&p, "div");

  const int expected_pen_y = top + (int)tc.text.GetHeight(); // 10 + 14 = 24
  ExpectTrue("font-restore-pen-y: font restored to base_px",
             (int)tc.text.GetPixelSize() == (int)base_px);
  ExpectTrue("font-restore-pen-y: pen.y corrected to restored lineheight",
             p.pen.y == expected_pen_y);
}

void TestSuppressOnlyDoesNotCrossBlockFontScopeStart() {
  // Rule: pending.suppress_only set by a zero-margin block
  // must NOT propagate through a block-level font-size scope boundary into
  // the first paragraph inside, even when the declared font-size is clamped
  // to the same pixel value as the current font (kTextPixelSizeMax reached).
  TestCtx tc;
  tc.paragraph_spacing = 0;  // isolate publisher CSS margin behavior
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  // Set font to max so 200% is clamped to the same value, exercising the
  // has_spec path that fires even when new_font_px resolves to 0.
  p.ts->SetPixelSize(20);  // kTextPixelSizeMax
  p.base_font_size_px = 20;
  xml_parse_utils::XmlParserOptions opts = MakeXmlOpts(&p);

  // <p> with margin:0 followed by a font-size:200% div whose first <p> has
  // margin-top:0.5em. The positive margin contributes one blank line; a
  // stale suppress-only flag must not add another across the font scope.
  // Using inline styles because the test does not populate a CSS class map.
  const std::string html =
      "<html><body>"
      "<p style=\"margin-top:0;margin-bottom:0\">placeholder</p>"
      "<div style=\"font-size:200%\">"
      "<p style=\"margin-top:0.5em\">Inner text</p>"
      "</div>"
      "</body></html>";
  xml_parse_utils::XmlParseResult r = xml_parse_utils::ParseXmlString(html, opts);
  ExpectTrue("suppress-font-scope: parse ok", r.ok);
  ExpectTrue("suppress-font-scope: page produced", book.GetPageCount() > 0);

  const u32 *buf = book.GetPage(0)->GetBuffer();
  const int len = book.GetPage(0)->GetLength();
  // One block boundary newline plus one blank line for the explicit margin.
  // Any further newline would indicate stale spacing from the outer scope.
  ExpectTrue("suppress-font-scope: no extra blank line before inner paragraph",
             CountBufValue(buf, len, '\n') == 2);
}

void TestCssSpacingNearBottomAdvancesScreen() {
  // Regression: when a pending block break comes from explicit CSS spacing
  // and only one line remains, keep paragraph rhythm by advancing to the
  // next screen instead of consuming the last line with a compressed break.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  p.buflen = 1;
  p.buf[0] = 'A';
  p.linebegan = true;
  p.current_screen_has_drawable_content = true;
  p.pending.line_break = true;
  p.pending.blank_lines = 0;
  p.pending.from_css = true;
  p.pending.advance_ok = false;
  p.screen = 0;

  const int line_step = tc.text.GetHeight() + tc.text.linespacing;
  const text_render_layout_utils::ReadingScreenMetrics metrics =
      text_render_layout_utils::ResolveReadingScreenMetricsForReadingScreen(
          false, 0, tc.text.margin.bottom,
          text_render_layout_utils::ResolveCompactReadingBottomMargin(
              tc.text.margin.bottom));
  (void)line_step;
  p.pen.y = metrics.max_height - metrics.bottom_margin;

  book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(&p, "p");

  ExpectTrue("css-spacing-bottom: advanced to next screen", p.screen == 1);
}

void TestOverflowContinuationKeepsParagraphBoundary() {
  // Regression from real EPUB trace: text overflow can leave the parser on
  // the next screen with linebegan=true but current_screen_has_drawable_content
  // still false.  That screen is not truly empty; the next paragraph must emit
  // a boundary instead of joining labels as "blackAbilities" or "tailsQueen".
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  p.buflen = 16;
  p.buf[0] = TEXT_SCREEN_BREAK;
  p.linebegan = true;
  p.current_screen_has_drawable_content = false;
  p.pending.line_break = true;
  p.pending.blank_lines = 1;
  p.pending.reason = "paragraph-top";
  p.pending.from_css = true;
  p.pending.advance_ok = false;
  p.screen = 1;
  p.pen.y = 66;

  book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(&p, "text");

  ExpectIntEq("overflow-continuation-boundary: stays on right screen",
              p.screen, 1);
  ExpectTrue("overflow-continuation-boundary: emits paragraph boundary",
             p.pen.y > 66);
}

void TestTextOverflowMarksNextScreenAsDrawable() {
  // Real Wings trace: a text segment can advance from the full-height left
  // screen to the compact right screen before it is emitted. The fresh right
  // screen must be marked non-empty after that emission, otherwise the next
  // paragraph treats it as top-of-page and drops CSS top spacing.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  p.screen = 0;
  p.pen.x = tc.text.margin.left;
  p.pen.y = 365;
  p.linebegan = false;
  p.current_screen_has_drawable_content = false;

  const char text[] = "Wars";
  std::vector<text_layout_utils::ShapedGlyph> run;
  bool has_rtl = false;
  ExpectTrue("text-overflow-drawable: shape text",
             text_layout_utils::ShapeTextRunUtf8(
                 text, strlen(text), nullptr, TestMeasureCodepoint, nullptr,
                 &run, &has_rtl));

  book_xml_text_emit::FlowEmitMetrics metrics{};
  metrics.display_width = 240;
  metrics.base_margin_left = tc.text.margin.left;
  metrics.margin_left = tc.text.margin.left;
  metrics.margin_right = tc.text.margin.right;
  metrics.lineheight = tc.text.GetHeight();
  metrics.linespacing = tc.text.linespacing;
  metrics.spaceadvance = TestMeasureCodepoint(' ', nullptr);
  metrics.text_already_transformed = false;
  metrics.screen_max_height = 400;
  metrics.screen_bottom_margin =
      tc.text.margin.bottom +
      text_render_layout_utils::kFullReadingScreenFooterGuardPx;
  metrics.overflow_threshold =
      metrics.screen_max_height - metrics.screen_bottom_margin;
  metrics.text_indent_px = 0;

  book_xml_text_emit::EmitFlowedShapedText(
      &p, text, run, false, std::vector<text_bidi_utils::BidiRun>(),
      metrics,
      [](parsedata_t *pd, int lh, void *) {
        book_xml_screen_advance::AdvanceParsedPageOnOverflow(pd, lh);
      },
      nullptr);

  ExpectIntEq("text-overflow-drawable: advanced to right screen", p.screen, 1);
  ExpectTrue("text-overflow-drawable: emitted visible text",
             p.linebegan);
  ExpectTrue("text-overflow-drawable: marks right screen non-empty",
             p.current_screen_has_drawable_content);
}

void TestCssTopSpacingKeepsRenderableSlotsAtKnownPens() {
  const int pens[] = {291, 320, 322, 333, 346};
  for (int i = 0; i < 5; i++) {
    TestCtx tc;
    Book book(tc.ctx);
    parsedata_t p = MakeParseData(tc, book);

    p.buflen = 1;
    p.buf[0] = 'A';
    p.linebegan = false;
    p.current_screen_has_drawable_content = true;
    p.pending.line_break = true;
    p.pending.blank_lines = 1;
    p.pending.reason = "paragraph-top";
    p.pending.from_css = true;
    p.pending.advance_ok = false;
    p.screen = 0;
    p.pen.y = pens[i];

    book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(&p, "p");

    char label[96];
    snprintf(label, sizeof(label), "css-top-known-pen-%d: stays on screen",
             pens[i]);
    const bool advances = pens[i] == 333 || pens[i] == 346;
    ExpectIntEq(label, p.screen, advances ? 1 : 0);
    if (pens[i] == 291 || pens[i] == 320 || pens[i] == 322) {
      snprintf(label, sizeof(label), "css-top-known-pen-%d: emits spacing",
               pens[i]);
      ExpectIntEq(label, p.pen.y, pens[i] + tc.text.GetHeight() +
                                      tc.text.linespacing);
    } else if (advances) {
      snprintf(label, sizeof(label), "css-top-known-pen-%d: advances safely",
               pens[i]);
      ExpectIntEq(label, p.pen.y,
                  tc.text.margin.top + tc.text.GetHeight());
    }
  }
}

void TestCssTopSpacingPreservesVisualParagraphGapNearBottom() {
  // Wings tribe pages use .contentsentry { margin-top: 1% }. After the image
  // and separator fixes, that one-line CSS gap should be preserved whenever it
  // still leaves room for at least two renderable content baselines.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  p.buflen = 1;
  p.buf[0] = 'A';
  p.linebegan = false;
  p.current_screen_has_drawable_content = true;
  p.pending.line_break = true;
  p.pending.blank_lines = 1;
  p.pending.reason = "paragraph-top";
  p.pending.from_css = true;
  p.pending.advance_ok = false;
  p.screen = 0;
  p.pen.y = 316;

  book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(&p, "p");

  ExpectIntEq("css-top-visual-gap: stays on left screen", p.screen, 0);
  ExpectIntEq("css-top-visual-gap: emits one-line publisher spacing",
              p.pen.y, 316 + tc.text.GetHeight() + tc.text.linespacing);
}

void TestCssTopOneLineSpacingNearBottomKeepsGapAndAdvances() {
  // Issue #198: with two renderable baselines left (333 and 346 under a 356px
  // guarded limit), the paragraph gap used to be dropped so the paragraph
  // could start on this screen. Every other paragraph keeps its gap, so the
  // missing one stood out. Keep the gap: move the paragraph to the next screen.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  p.buflen = 1;
  p.buf[0] = 'A';
  p.linebegan = false;
  p.current_screen_has_drawable_content = true;
  p.pending.line_break = true;
  p.pending.blank_lines = 1;
  p.pending.reason = "paragraph-top";
  p.pending.from_css = true;
  p.pending.advance_ok = false;
  p.screen = 0;

  const int line_step = tc.text.GetHeight() + tc.text.linespacing;
  const text_render_layout_utils::ReadingScreenMetrics metrics =
      text_render_layout_utils::ResolveReadingScreenMetricsForReadingScreen(
          false, 0, tc.text.margin.bottom,
          text_render_layout_utils::ResolveCompactReadingBottomMargin(
              tc.text.margin.bottom));
  p.pen.y = metrics.max_height - metrics.bottom_margin - line_step;

  book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(&p, "p");

  ExpectIntEq("css-top-one-line: advances to next screen", p.screen, 1);
  ExpectIntEq("css-top-one-line: starts at fresh baseline", p.pen.y,
              tc.text.margin.top + tc.text.GetHeight());
}

void TestUserParagraphSpacingNearBottomKeepsGapAndAdvances() {
  // Issue #198 (Wizard of Oz, paragraph spacing 1 line): the user's spacing
  // is not CSS-sourced. With only two slots left it must not be collapsed.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  p.buflen = 1;
  p.buf[0] = 'A';
  p.linebegan = true;
  p.current_screen_has_drawable_content = true;
  p.pending.line_break = true;
  p.pending.blank_lines = 1;
  p.pending.reason = "paragraph";
  p.pending.from_css = false;
  p.pending.advance_ok = false;
  p.screen = 0;

  const int line_step = tc.text.GetHeight() + tc.text.linespacing;
  const text_render_layout_utils::ReadingScreenMetrics metrics =
      text_render_layout_utils::ResolveReadingScreenMetricsForReadingScreen(
          false, 0, tc.text.margin.bottom,
          text_render_layout_utils::ResolveCompactReadingBottomMargin(
              tc.text.margin.bottom));
  // Last line of the previous paragraph sits two slots above the limit: the
  // mandatory break leaves two slots, one short of gap + two lines.
  p.pen.y = metrics.max_height - metrics.bottom_margin - 2 * line_step;

  book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(&p, "text");

  ExpectIntEq("user-spacing-near-bottom: advances to next screen", p.screen,
              1);
  ExpectIntEq("user-spacing-near-bottom: starts at fresh baseline", p.pen.y,
              tc.text.margin.top + tc.text.GetHeight());
}

void TestInlineImageMarksScreenAsDrawableContent() {
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  InlineImageMetadata meta{};
  meta.ok = true;
  meta.width = 1920;
  meta.height = 1231;

  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  plan.draw_width = 216;
  plan.draw_height = 138;
  plan.line_break_before = false;
  plan.advance_before = false;
  plan.consume_rest_of_screen = false;
  plan.vertical_space_after_draw = 139;
  plan.next_text_screen = 0;
  plan.page_breaks = 0;
  ConfigureBookInlineImageStub(meta, plan, true);

  p.docpath = "OPS/chapter.xhtml";
  p.pen.x = tc.text.margin.left;
  p.pen.y = tc.text.margin.top + tc.text.GetHeight();
  p.linebegan = false;
  p.current_screen_has_drawable_content = false;

  const char *attr[] = {"src", "images/pg11a.jpg", nullptr};
  epub_css_class_map::CssClassMargins elem_css{};
  ImageHandlerFns fns{};
  fns.linefeed = [](parsedata_t *pd) {
    book_xml_screen_advance::Linefeed(pd);
  };
  fns.advance_screen = [](parsedata_t *pd) {
    book_xml_screen_advance::AdvanceParsedScreen(pd);
  };
  fns.advance_page_overflow = [](parsedata_t *pd, int lh) {
    book_xml_screen_advance::AdvanceParsedPageOnOverflow(pd, lh);
  };
  fns.emit_chardata = [](parsedata_t *pd, const char *txt, int len) {
    xml::book::chardata(pd, txt, len);
  };

  HandleInlineImageStart(&p, &tc.text, attr, elem_css, fns);

  ExpectTrue("image-drawable: image token emitted",
             BufContains(p.buf, p.buflen, TEXT_IMAGE));
  ExpectTrue("image-drawable: screen marked non-empty after band image",
             p.current_screen_has_drawable_content);

  ResetBookInlineImageStubState();
}

void TestStyledBandImageWithoutMarginTopDoesNotAddDefaultTopSpace() {
  // Regression: a BAND image with a style attribute but no margin-top was
  // receiving a default top linefeed when another image preceded it. That extra
  // line accumulated in image-heavy spine pages and pushed following text to
  // the next screen.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  InlineImageMetadata meta{};
  meta.ok = true;
  meta.width = 194;
  meta.height = 8;

  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  plan.draw_width = 194;
  plan.draw_height = 8;
  plan.line_break_before = false;
  plan.advance_before = false;
  plan.consume_rest_of_screen = false;
  plan.vertical_space_after_draw = 8;
  plan.next_text_screen = 0;
  plan.page_breaks = 0;
  ConfigureBookInlineImageStub(meta, plan, true);

  p.docpath = "OPS/chapter.xhtml";
  p.pen.x = tc.text.margin.left;
  p.pen.y = 100;
  p.linebegan = false;
  p.current_screen_has_drawable_content = true;
  parse_append_page_byte(&p, 'x');
  parse_append_page_byte(&p, TEXT_IMAGE);
  parse_append_page_byte(&p, 99);

  const char *attr[] = {"src", "images/pg18a.jpg", "style", "width:80%",
                        nullptr};
  epub_css_class_map::CssClassMargins elem_css{};
  ImageHandlerFns fns{};
  fns.linefeed = [](parsedata_t *pd) {
    book_xml_screen_advance::Linefeed(pd);
  };
  fns.advance_screen = [](parsedata_t *pd) {
    book_xml_screen_advance::AdvanceParsedScreen(pd);
  };
  fns.advance_page_overflow = [](parsedata_t *pd, int lh) {
    book_xml_screen_advance::AdvanceParsedPageOnOverflow(pd, lh);
  };
  fns.emit_chardata = [](parsedata_t *pd, const char *txt, int len) {
    xml::book::chardata(pd, txt, len);
  };

  HandleInlineImageStart(&p, &tc.text, attr, elem_css, fns);

  ExpectTrue("styled-band-no-margin-top: no default top linefeed",
             p.pen.y == 108);

  ResetBookInlineImageStubState();
}

void TestPostImageCssSpacingFlushesNearBottom() {
  // Regression guard: after a BAND image on the current screen, CSS pending
  // spacing for the next paragraph must still flush near bottom-of-screen.
  // Without drawable-content tracking from image emission, Phase 2 is skipped.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  InlineImageMetadata meta{};
  meta.ok = true;
  meta.width = 1920;
  meta.height = 1231;

  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  plan.draw_width = 216;
  plan.draw_height = 32;
  plan.line_break_before = false;
  plan.advance_before = false;
  plan.consume_rest_of_screen = false;
  plan.vertical_space_after_draw = 0;
  plan.next_text_screen = 0;
  plan.page_breaks = 0;
  ConfigureBookInlineImageStub(meta, plan, true);

  p.docpath = "OPS/chapter.xhtml";
  p.screen = 0;
  p.linebegan = false;
  p.current_screen_has_drawable_content = false;

  const int line_step = tc.text.GetHeight() + tc.text.linespacing;
  const text_render_layout_utils::ReadingScreenMetrics metrics =
      text_render_layout_utils::ResolveReadingScreenMetricsForReadingScreen(
          false, 0, tc.text.margin.bottom,
          text_render_layout_utils::ResolveCompactReadingBottomMargin(
              tc.text.margin.bottom));
  const int target_usable = line_step;
  p.pen.x = tc.text.margin.left;
  p.pen.y = metrics.max_height - metrics.bottom_margin - target_usable;

  const char *img_attr[] = {"src", "images/pg11a.jpg", nullptr};
  epub_css_class_map::CssClassMargins elem_css{};
  ImageHandlerFns fns{};
  fns.linefeed = [](parsedata_t *pd) {
    book_xml_screen_advance::Linefeed(pd);
  };
  fns.advance_screen = [](parsedata_t *pd) {
    book_xml_screen_advance::AdvanceParsedScreen(pd);
  };
  fns.advance_page_overflow = [](parsedata_t *pd, int lh) {
    book_xml_screen_advance::AdvanceParsedPageOnOverflow(pd, lh);
  };
  fns.emit_chardata = [](parsedata_t *pd, const char *txt, int len) {
    xml::book::chardata(pd, txt, len);
  };

  HandleInlineImageStart(&p, &tc.text, img_attr, elem_css, fns);
  ExpectTrue("post-image-spacing: image marks screen as drawable",
             p.current_screen_has_drawable_content);

  const int screen_before_flush = p.screen;
  book_xml_screen_advance::QueueBlockSpacingLines(
      &p, 2, "p", "paragraph-top-css", true);
  book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(&p, "text");

  // The gap and two lines no longer fit below the image: Phase 2 keeps the
  // gap by advancing (#198). A skipped Phase 2 would stay on this screen.
  ExpectIntEq("post-image-spacing: flush advances to keep the gap",
              p.screen, screen_before_flush + 1);
  ExpectIntEq("post-image-spacing: next block starts at fresh baseline",
              p.pen.y, tc.text.margin.top + tc.text.GetHeight());

  ResetBookInlineImageStubState();
}

void TestDecorativeBandImageSuppressesWrapperMargins() {
  // Regression from Wings of Fire tribe pages: a thin title/separator image
  // inside <p class="centerimage2"> inherited margin:10%, costing one line
  // before and one line after the 10px ornament. The ornament itself is the
  // separator; its wrapper margins must not consume paragraph slots.
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);

  InlineImageMetadata meta{};
  meta.ok = true;
  meta.width = 1200;
  meta.height = 55;

  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  plan.draw_width = 216;
  plan.draw_height = 10;
  plan.line_break_before = false;
  plan.advance_before = false;
  plan.consume_rest_of_screen = false;
  plan.vertical_space_after_draw = 10;
  plan.next_text_screen = 0;
  plan.page_breaks = 0;
  ConfigureBookInlineImageStub(meta, plan, true);

  p.docpath = "OEBPS/Text/part0006.xhtml";
  p.screen = 0;
  p.in_paragraph = true;
  p.paragraph_has_content = false;
  p.linebegan = false;
  p.current_screen_has_drawable_content = true;
  p.pen.x = tc.text.margin.left;
  p.pen.y = 225;
  p.pending.line_break = true;
  p.pending.blank_lines = 1;
  p.pending.reason = "paragraph-top";
  p.pending.from_css = true;
  p.pending.advance_ok = true;

  const char *img_attr[] = {"src", "../Images/image00182.jpeg", nullptr};
  epub_css_class_map::CssClassMargins elem_css{};
  ImageHandlerFns fns{};
  fns.linefeed = [](parsedata_t *pd) {
    book_xml_screen_advance::Linefeed(pd);
  };
  fns.advance_screen = [](parsedata_t *pd) {
    book_xml_screen_advance::AdvanceParsedScreen(pd);
  };
  fns.advance_page_overflow = [](parsedata_t *pd, int lh) {
    book_xml_screen_advance::AdvanceParsedPageOnOverflow(pd, lh);
  };
  fns.emit_chardata = [](parsedata_t *pd, const char *txt, int len) {
    xml::book::chardata(pd, txt, len);
  };

  HandleInlineImageStart(&p, &tc.text, img_attr, elem_css, fns);

  ExpectIntEq("decorative-band: only consumes drawn separator height",
              p.pen.y, 235);
  ExpectFalse("decorative-band: wrapper paragraph remains non-content",
              p.paragraph_has_content);
  ExpectFalse("decorative-band: clears pending wrapper spacing",
              p.pending.line_break);
  ExpectIntEq("decorative-band: clears pending optional spacing",
              p.pending.blank_lines, 0);

  ResetBookInlineImageStubState();
}

void TestBandImageSeparatorSequenceMatchesRenderedHeight() {
  // Wings of Fire tribe pages use one paragraph for the dragon image, another
  // for the title/separator image, then a text paragraph. The renderer consumes
  // those two band image heights back-to-back, so parser state must do the same.
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  p.docpath = "OEBPS/Text/part0006.xhtml";
  p.screen = 0;
  p.pen.x = tc.text.margin.left;
  p.pen.y = 24;

  ImageHandlerFns fns{};
  fns.linefeed = [](parsedata_t *pd) {
    book_xml_screen_advance::Linefeed(pd);
  };
  fns.advance_screen = [](parsedata_t *pd) {
    book_xml_screen_advance::AdvanceParsedScreen(pd);
  };
  fns.advance_page_overflow = [](parsedata_t *pd, int lh) {
    book_xml_screen_advance::AdvanceParsedPageOnOverflow(pd, lh);
  };
  fns.emit_chardata = [](parsedata_t *pd, const char *txt, int len) {
    xml::book::chardata(pd, txt, len);
  };

  epub_css_class_map::CssClassMargins elem_css{};
  const char *image_p_attr[] = {"style", "margin:10% 0", nullptr};
  const char *text_p_attr[] = {"style", "margin-top:1%;margin-bottom:0", nullptr};

  InlineImageMetadata main_meta{};
  main_meta.ok = true;
  main_meta.width = 1200;
  main_meta.height = 1040;
  InlineImageLayoutPlan main_plan{};
  main_plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  main_plan.draw_width = 216;
  main_plan.draw_height = 187;
  main_plan.vertical_space_after_draw = 187;
  ConfigureBookInlineImageStub(main_meta, main_plan, true);

  bool early = false;
  book_xml_block_handler::HandleBlockElementStart(&p, &tc.text, "p",
                                                  image_p_attr, elem_css, "",
                                                  &early);
  const char *main_img_attr[] = {"src", "../Images/image00181.jpeg", nullptr};
  HandleInlineImageStart(&p, &tc.text, main_img_attr, elem_css, fns);
  book_xml_block_handler::HandleBlockElementEnd(&p, &tc.text, "p");
  parse_pop(&p);
  ExpectIntEq("band-sequence: main image consumes only draw height", p.pen.y, 211);
  ExpectTrue("band-sequence: remembers image-only paragraph",
             p.last_block_was_standalone_band_image);

  InlineImageMetadata sep_meta{};
  sep_meta.ok = true;
  sep_meta.width = 1200;
  sep_meta.height = 55;
  InlineImageLayoutPlan sep_plan{};
  sep_plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  sep_plan.draw_width = 216;
  sep_plan.draw_height = 10;
  sep_plan.vertical_space_after_draw = 10;
  ConfigureBookInlineImageStub(sep_meta, sep_plan, true);

  early = false;
  book_xml_block_handler::HandleBlockElementStart(&p, &tc.text, "p",
                                                  image_p_attr, elem_css, "",
                                                  &early);
  ExpectIntEq("band-sequence: separator starts without parser-only linefeed",
              p.pen.y, 211);
  const char *sep_img_attr[] = {"src", "../Images/image00182.jpeg", nullptr};
  HandleInlineImageStart(&p, &tc.text, sep_img_attr, elem_css, fns);
  book_xml_block_handler::HandleBlockElementEnd(&p, &tc.text, "p");
  parse_pop(&p);
  ExpectIntEq("band-sequence: separator consumes only draw height", p.pen.y, 221);
  ExpectTrue("band-sequence: remembers separator-only paragraph",
             p.last_block_was_standalone_band_image);

  early = false;
  book_xml_block_handler::HandleBlockElementStart(&p, &tc.text, "p",
                                                  text_p_attr, elem_css, "",
                                                  &early);
  ExpectIntEq("band-sequence: text starts immediately after separator",
              p.pen.y, 221);
  ExpectFalse("band-sequence: consumed image-only suppression",
              p.last_block_was_standalone_band_image);
  ExpectFalse("band-sequence: no pending top spacing after separator",
              p.pending.line_break);
  ExpectIntEq("band-sequence: no optional top spacing after separator",
              p.pending.blank_lines, 0);

  ResetBookInlineImageStubState();
}

void TestBodyTextIndentIsInheritedAndClassZeroOverrides() {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  const char *css = "body{text-indent:1.65em}.left{text-indent:0}";
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  xml_parse_utils::XmlParserOptions opts = MakeXmlOpts(&p);

  const std::string html =
      "<html><body><p class=\"left\">Alpha</p><p>Bravo</p></body></html>";
  const xml_parse_utils::XmlParseResult r =
      xml_parse_utils::ParseXmlString(html, opts);
  ExpectTrue("body-indent: parse ok", r.ok);
  ExpectTrue("body-indent: page produced", book.GetPageCount() > 0);

  const u32 *buf = book.GetPage(0)->GetBuffer();
  const int len = book.GetPage(0)->GetLength();
  ExpectIntEq("body-indent: class zero keeps first paragraph flush",
              LineStartXBefore(buf, len, 'A'), -1);
  ExpectTrue("body-indent: following paragraph inherits body indent",
             LineStartXBefore(buf, len, 'B') > tc.text.margin.left);
}

void TestImageOnlyParagraphKeepsExplicitBottomMargin() {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  const char *css = ".artpgbrkabovespacebelow{margin-bottom:4em}";
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  p.docpath = "OEBPS/Text/prologue.xhtml";
  p.screen = 0;
  p.pen.x = tc.text.margin.left;
  p.pen.y = 24;

  InlineImageMetadata meta{};
  meta.ok = true;
  meta.width = 900;
  meta.height = 240;
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  plan.draw_width = 216;
  plan.draw_height = 58;
  plan.vertical_space_after_draw = 58;
  ConfigureBookInlineImageStub(meta, plan, true);

  epub_css_class_map::CssClassMargins elem_css{};
  elem_css.margin_bottom.unit =
      book_xml_css_style_utils::MarginTopResult::Unit::Em;
  elem_css.margin_bottom.value = 400;
  const char *p_attr[] = {"class", "artpgbrkabovespacebelow", nullptr};
  bool early = false;
  book_xml_block_handler::HandleBlockElementStart(
      &p, &tc.text, "p", p_attr, elem_css,
      "artpgbrkabovespacebelow", &early);

  ImageHandlerFns fns{};
  fns.linefeed = [](parsedata_t *pd) { book_xml_screen_advance::Linefeed(pd); };
  fns.advance_screen = [](parsedata_t *pd) {
    book_xml_screen_advance::AdvanceParsedScreen(pd);
  };
  fns.advance_page_overflow = [](parsedata_t *pd, int lh) {
    book_xml_screen_advance::AdvanceParsedPageOnOverflow(pd, lh);
  };
  fns.emit_chardata = [](parsedata_t *pd, const char *txt, int len) {
    xml::book::chardata(pd, txt, len);
  };
  const char *img_attr[] = {"src", "../Images/prologue.jpg", nullptr};
  HandleInlineImageStart(&p, &tc.text, img_attr, elem_css, fns);
  book_xml_block_handler::HandleBlockElementEnd(&p, &tc.text, "p");

  ExpectTrue("image-bottom-margin: queues explicit spacing",
             p.pending.from_css);
  ExpectTrue("image-bottom-margin: keeps substantial 4em gap",
             p.pending.blank_lines >= 3);
  ResetBookInlineImageStubState();
}

void TestPublisherMarginsAreIndependent() {
  for (bool vertical : {false, true}) {
    for (bool horizontal : {false, true}) {
      for (bool per_book : {false, true}) {
        TestCtx tc;
        tc.paragraph_spacing = 0;
        tc.publisher_block_margins = per_book ? !vertical : vertical;
        tc.publisher_horizontal_margins = per_book ? !horizontal : horizontal;
        Book book(tc.ctx);
        if (per_book) {
          book.SetStylePublisherBlockMarginsOverride(vertical ? 1 : 0);
          book.SetStylePublisherHorizontalMarginsOverride(horizontal ? 1 : 0);
        }
        parsedata_t p = MakeParseData(tc, book);
        p.linebegan = true;
        const char *attr[] = {
            // Both sides below the publisher cap, a tenth of 240 px.
            "style", "margin-left:20px;margin-right:16px;margin-top:48px",
            nullptr};
        epub_css_class_map::CssClassMargins elem_css{};
        bool early = false;
        book_xml_block_handler::HandleBlockElementStart(
            &p, &tc.text, "blockquote", attr, elem_css, "", &early);
        ExpectIntEq("publisher left margin follows side setting",
                    parse_current_block_margin_left(&p), horizontal ? 20 : 0);
        ExpectIntEq("publisher right margin follows side setting",
                    parse_current_block_margin_right(&p), horizontal ? 16 : 0);
        ExpectTrue("publisher vertical spacing is independent of sides",
                   (p.pending.blank_lines > 0) == vertical);
      }
    }
  }
}

// h1 to h3 obey the reader's publisher settings like every other block.
static std::vector<u32> HeadingTokens(const std::string &tag,
                                      const char *heading_style, bool vertical,
                                      bool horizontal) {
  TestCtx tc;
  tc.publisher_block_margins = vertical;
  tc.publisher_horizontal_margins = horizontal;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  const std::string html = "<html><body><p>a</p><" + tag + " style='" +
                           heading_style + "'>T</" + tag +
                           "><p>b</p></body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  Page *page = book.GetPage(0);
  return std::vector<u32>(page->GetBuffer(),
                          page->GetBuffer() + page->GetLength());
}

void TestHeadingsFollowPublisherSettings() {
  const char *top = "margin-top:5em";
  const char *sides = "margin-left:20px;margin-right:16px";
  for (const char *tag : {"h1", "h2", "h3"}) {
    const std::vector<u32> plain = HeadingTokens(tag, "", false, false);
    ExpectTrue("heading top margin ignored when publisher spacing is off",
               HeadingTokens(tag, top, false, false) == plain);
    ExpectTrue("heading side margins ignored when publisher sides are off",
               HeadingTokens(tag, sides, false, false) == plain);
    ExpectTrue("heading top margin kept when publisher spacing is on",
               HeadingTokens(tag, top, true, false) !=
                   HeadingTokens(tag, "", true, false));
    ExpectTrue("heading side margins kept when publisher sides are on",
               HeadingTokens(tag, sides, false, true) !=
                   HeadingTokens(tag, "", false, true));
  }
}

// The end tag of a block uses that block's own bottom margin, whatever blocks
// it holds.
static std::vector<u32> BodyTokens(const std::string &body) {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  xml_parse_utils::ParseXmlString("<html><body>" + body + "</body></html>",
                                  MakeXmlOpts(&p));
  Page *page = book.GetPage(0);
  return std::vector<u32>(page->GetBuffer(),
                          page->GetBuffer() + page->GetLength());
}

void TestNestedBlocksKeepTheirBottomMargin() {
  const std::string next = "<p>b</p>";
  for (const std::string tag :
       {"div", "blockquote", "aside", "figure", "caption", "dd"}) {
    const std::string open = "<" + tag + " style='margin-bottom:4em'>";
    const std::string close = "</" + tag + ">";
    const std::string inner = "<" + tag + ">a" + close;
    const std::vector<u32> wide = BodyTokens(open + "a" + close + next);
    const std::vector<u32> none = BodyTokens("<" + tag + ">a" + close + next);
    ExpectTrue("fixture: the margin shows", wide != none);
    ExpectTrue("outer margin survives a nested block",
               BodyTokens(open + inner + close + next).size() >= wide.size());
    ExpectTrue("outer margin survives a nested block and text after it",
               BodyTokens(open + inner + "c" + close + next).size() >
                   BodyTokens("<" + tag + ">" + inner + "c" + close + next)
                       .size());
  }
  // A zero margin on the outer block does not take away the inner one.
  const std::string inner = "<div style='margin-bottom:4em'>a</div>";
  ExpectTrue("zero outer margin keeps the inner margin",
             BodyTokens("<div style='margin-bottom:0'>" + inner + "</div>" +
                        next) == BodyTokens("<div>" + inner + "</div>" + next));
}

// Regression (#195): Calibre conversions nest body (5pt), div (1em) and p
// (1em) margins. Summed without a limit they leave a 240 px vertical column
// with less than two thirds of its width for text. The accumulated publisher
// margin is capped per side at a tenth of the screen width.
static int CalibreNestedLineStartX(int display_width, bool horizontal) {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  tc.publisher_horizontal_margins = horizontal;
  tc.text.display.width = display_width;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  const char *css =
      ".calibre2{display:block;margin-left:5pt;margin-right:5pt}\n"
      ".calibre3{display:block;margin-left:1em;margin-right:1em}\n";
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  const std::string html =
      "<html><body class=\"calibre2\"><div class=\"calibre3\">"
      "<p class=\"calibre3\">Q aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa "
      "aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa "
      "aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa aaaa Z</p></div></body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  if (book.GetPageCount() < 1)
    return -1;
  const u32 *buf = book.GetPage(0)->GetBuffer();
  const int x = LineStartXBefore(buf, book.GetPage(0)->GetLength(), 'Z');
  // No line-start marker: the line begins at the plain text margin.
  return x < 0 ? tc.text.margin.left : x;
}

void TestNestedPublisherMarginsAreCapped() {
  const int margin_left = Text().margin.left;
  ExpectIntEq("nested margins: capped to width/10 on a 240 px column",
              CalibreNestedLineStartX(240, true), margin_left + 240 / 10);
  // 35 px of nested margins fit under the 40 px cap of a 400 px screen.
  ExpectIntEq("nested margins: kept below the cap on a 400 px screen",
              CalibreNestedLineStartX(400, true), margin_left + 35);
  ExpectIntEq("nested margins: publisher sides off ignores them",
              CalibreNestedLineStartX(240, false), margin_left);
}

void TestPageBreakBeforeAlwaysUsesHardBreak() {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  xml_parse_utils::XmlParserOptions opts = MakeXmlOpts(&p);

  const std::string html =
      "<html><body>"
      "<p>entry one</p>"
      "<div style=\"page-break-before:always;padding-top:10%\">entry two</div>"
      "</body></html>";

  xml_parse_utils::XmlParseResult r = xml_parse_utils::ParseXmlString(html, opts);
  ExpectTrue("hard-break: parse ok", r.ok);
  ExpectTrue("hard-break: creates second logical page", book.GetPageCount() >= 2);
}

void TestLargeFontPaginationDoesNotDropTextAcrossPages() {
  TestCtx tc;
  tc.text.SetPixelSize(20);
  tc.text.linespacing = 2;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  xml_parse_utils::XmlParserOptions opts = MakeXmlOpts(&p);

  std::string expected;
  std::string html = "<html><body><p>";
  for (int i = 0; i < 220; i++) {
    char word[32];
    snprintf(word, sizeof(word), "w%03d", i);
    if (i > 0) {
      html += " ";
      expected += " ";
    }
    html += word;
    expected += word;
  }
  html += "</p></body></html>";

  const xml_parse_utils::XmlParseResult r =
      xml_parse_utils::ParseXmlString(html, opts);
  ExpectTrue("large-font-continuity: parse ok", r.ok);
  ExpectTrue("large-font-continuity: spans multiple pages",
             book.GetPageCount() > 1);

  const std::string actual = ExtractVisibleAsciiFromPages(book);
  ExpectTrue("large-font-continuity: all text preserved",
             actual.find(expected) != std::string::npos);
}

} // namespace

#include "xml_page_rendering_cases.h"


// Issue #180: author classes on <b> and <br> must behave like the bare tags.
// <br> always yields exactly one linefeed, even with display:block.
std::string ParseToTokenText(const char *css, const char *body_html) {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  const std::string html = std::string("<html><body>") + body_html + "</body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  std::string out;
  for (int pi = 0; pi < book.GetPageCount(); ++pi) {
    const u32 *b = book.GetPage(pi)->GetBuffer();
    const int n = book.GetPage(pi)->GetLength();
    for (int i = 0; i < n; ++i) {
      if (b[i] == TEXT_BOLD_ON) out += "<B>";
      else if (b[i] == TEXT_BOLD_OFF) out += "</B>";
      else if (b[i] == '\n') out += "|";
      else if (b[i] >= 32 && b[i] < 127) out.push_back((char)b[i]);
    }
  }
  return out;
}

void TestClassedBoldAndDisplayBlockBr() {
  const char *css = ".bold {\n  font-weight: bold;\n}\n.block {\n  display: block;\n}";
  ExpectTrue("class-bold: b.bold matches bare b",
             ParseToTokenText(css, "<p>a <b class=\"bold\">x</b> y</p>") ==
             ParseToTokenText(css, "<p>a <b>x</b> y</p>"));
  ExpectTrue("class-bold: b.other matches bare b",
             ParseToTokenText(css, "<p>a <b class=\"other\">x</b> y</p>") ==
             ParseToTokenText(css, "<p>a <b>x</b> y</p>"));
  ExpectTrue("class-bold: span.bold bolds only the span",
             ParseToTokenText(css, "<p>a <span class=\"bold\">x</span> y</p>") ==
             "a <B>x</B> y");
  const char *brs[] = {"<div>one<br class=\"block\"/>two</div>",
                       "<div><span>one</span><br class=\"block\"/><span>two</span></div>",
                       "<div><b>one</b><br class=\"block\"/>two</div>",
                       "<p>one<br class=\"block\"/>two</p>"};
  const char *plain[] = {"<div>one<br/>two</div>",
                         "<div><span>one</span><br/><span>two</span></div>",
                         "<div><b>one</b><br/>two</div>",
                         "<p>one<br/>two</p>"};
  for (int i = 0; i < 4; ++i)
    ExpectTrue("br-block: display:block br emits one linefeed like bare br",
               ParseToTokenText(css, brs[i]) == ParseToTokenText(css, plain[i]));
}

// #189: class text-decoration drives strike/underline/overline tokens.
std::string ParseToDecoText(const char *css, const char *body_html) {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  const std::string html = std::string("<html><body>") + body_html + "</body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  std::string out;
  for (int pi = 0; pi < book.GetPageCount(); ++pi) {
    const u32 *b = book.GetPage(pi)->GetBuffer();
    const int n = book.GetPage(pi)->GetLength();
    for (int i = 0; i < n; ++i) {
      if (b[i] == TEXT_STRIKETHROUGH_ON) out += "<S>";
      else if (b[i] == TEXT_STRIKETHROUGH_OFF) out += "</S>";
      else if (b[i] == TEXT_UNDERLINE_ON) out += "<U>";
      else if (b[i] == TEXT_UNDERLINE_OFF) out += "</U>";
      else if (b[i] == TEXT_OVERLINE_ON) out += "<O>";
      else if (b[i] == TEXT_OVERLINE_OFF) out += "</O>";
      else if (b[i] >= 'a' && b[i] <= 'z') out.push_back((char)b[i]);
    }
  }
  return out;
}

void TestClassTextDecoration() {
  const char *css =
      ".s{text-decoration:line-through}\n"
      ".blk{color:#000;text-decoration:line-through solid .8em}\n"
      ".u{text-decoration-line:underline}\n"
      ".o{text-decoration:overline}\n"
      ".n{text-decoration:none}\n";
  ExpectTrue("deco: line-through class strikes span",
             ParseToDecoText(css, "<p>a<span class=\"s\">b</span>c</p>") ==
             "a<S>b</S>c");
  ExpectTrue("deco: line-through with extra values still strikes",
             ParseToDecoText(css, "<p>a<span class=\"blk\">b</span>c</p>") ==
             "a<S>b</S>c");
  ExpectTrue("deco: text-decoration-line underline",
             ParseToDecoText(css, "<p>a<span class=\"u\">b</span>c</p>") ==
             "a<U>b</U>c");
  ExpectTrue("deco: overline",
             ParseToDecoText(css, "<p>a<span class=\"o\">b</span>c</p>") ==
             "a<O>b</O>c");
  ExpectTrue("deco: none clears inherited underline",
             ParseToDecoText(css, "<p><span class=\"u\">a<span class=\"n\">b</span>c</span></p>") ==
             "<U>a</U>b<U>c</U>");
  ExpectTrue("deco: unrelated class adds nothing",
             ParseToDecoText(css, "<p>a<span class=\"zzz\">b</span>c</p>") == "abc");
}

// #189: publisher colour tokens. Text colour prints as [rrggbb ... ], an
// inline background as {rrggbb ... }; 0 arguments close them.
std::string ParseToColorText(const char *css, const char *body_html,
                             int *pages_out = nullptr) {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  const std::string html = std::string("<html><body>") + body_html + "</body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  std::string out;
  if (pages_out) *pages_out = book.GetPageCount();
  for (int pi = 0; pi < book.GetPageCount(); ++pi) {
    if (pi > 0) out += "#";
    const u32 *b = book.GetPage(pi)->GetBuffer();
    const int n = book.GetPage(pi)->GetLength();
    for (int i = 0; i < n; ++i) {
      if ((b[i] == TEXT_COLOR || b[i] == TEXT_BG_COLOR) && i + 1 < n) {
        char tmp[24];
        const bool fg = b[i] == TEXT_COLOR;
        const u32 arg = b[++i];
        if (arg == 0)
          snprintf(tmp, sizeof(tmp), "%s", fg ? "]" : "}");
        else
          snprintf(tmp, sizeof(tmp), "%s%06x", fg ? "[" : "{", (unsigned)(arg & 0xFFFFFF));
        out += tmp;
      } else if (b[i] == TEXT_FONT_SIZE && i + 1 < n) {
        ++i;
      } else if (b[i] >= 'a' && b[i] <= 'z') {
        out.push_back((char)b[i]);
      }
    }
  }
  return out;
}

// A later or more specific rule wins over the opposite earlier one. Each case
// must draw like the winning declaration alone.
static std::string ParseSheets(const std::vector<std::string> &sheets,
                               const std::string &body) {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  for (size_t i = 0; i < sheets.size(); ++i) {
    epub_css_class_map::CssClassMap parsed;
    epub_css_class_map::ParseCssIntoClassMap(sheets[i].c_str(), sheets[i].size(),
                                             &parsed);
    epub_stylesheet_utils::MergeRules(parsed, &p.css_class_map);
  }
  const std::string html = "<html><body>" + body + "</body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  std::string out;
  for (int pi = 0; pi < book.GetPageCount(); ++pi) {
    const u32 *b = book.GetPage(pi)->GetBuffer();
    const int n = book.GetPage(pi)->GetLength();
    out += "#";
    for (int i = 0; i < n; i = text_token_utils::NextToken(b, n, i)) {
      char tmp[16];
      if (b[i] >= 32 && b[i] < 127)
        out.push_back((char)b[i]);
      else if (b[i] == '\n')
        out += "|";
      else {
        snprintf(tmp, sizeof(tmp), "<%x>", (unsigned)b[i]);
        out += tmp;
      }
    }
  }
  return out;
}

void TestOppositeCssRules() {
  struct Pair {
    const char *on, *off, *tag;
  };
  const Pair pairs[] = {
      {"display:none", "display:block", "span"},
      {"display:none", "display:inline", "span"},
      {"font-weight:bold", "font-weight:normal", "span"},
      {"font-style:italic", "font-style:normal", "span"},
      {"text-decoration:underline", "text-decoration:none", "span"},
      {"text-decoration:line-through", "text-decoration:none", "span"},
      {"text-decoration:overline", "text-decoration:none", "span"},
      {"vertical-align:super", "vertical-align:baseline", "span"},
      {"vertical-align:sub", "vertical-align:baseline", "span"},
      {"vertical-align:super", "vertical-align:sub", "span"},
      {"page-break-before:always", "page-break-before:auto", "div"},
      {"page-break-after:always", "page-break-after:auto", "div"},
      {"page-break-inside:avoid", "page-break-inside:auto", "div"},
      {"list-style-type:none", "list-style-type:disc", "ul"},
      {"text-transform:uppercase", "text-transform:none", "span"},
  };
  for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i) {
    for (int dir = 0; dir < 2; ++dir) {
      const std::string a = dir ? pairs[i].off : pairs[i].on;
      const std::string b = dir ? pairs[i].on : pairs[i].off;
      const std::string tag = pairs[i].tag;
      const std::string ra = ".x{" + a + "}", rb = ".x{" + b + "}";
      const std::string tag_a = tag + ".zz{}" + tag + "{" + a + "}";
      auto body = [&](const std::string &attrs) {
        const std::string inner =
            tag == "ul" ? "<ul" + attrs + "><li>word</li></ul>"
                        : "<" + tag + attrs + ">word</" + tag + ">";
        return tag == "span" ? "<p>one " + inner + " two</p>"
                             : "<p>one</p>" + inner + "<p>two</p>";
      };
      const std::string x = body(" class=\"x\"");
      const std::string want = ParseSheets({rb}, x);
      const std::string label = "css opposite: " + a + " then " + b;
      ExpectTrue((label + ", one sheet").c_str(),
                 ParseSheets({ra + rb}, x) == want);
      ExpectTrue((label + ", two sheets").c_str(),
                 ParseSheets({ra, rb}, x) == want);
      ExpectTrue((label + ", tag then class").c_str(),
                 ParseSheets({tag_a, rb}, x) == want);
      ExpectTrue((label + ", class over a later tag rule").c_str(),
                 ParseSheets({rb, tag_a}, x) == want);
      ExpectTrue((label + ", class then inline").c_str(),
                 ParseSheets({ra}, body(" class=\"x\" style=\"" + b + "\"")) ==
                     ParseSheets({}, body(" style=\"" + b + "\"")));
    }
  }
  // The map keeps no order between classes: hiding, normal weight and no
  // underline still win among the classes of one element.
  const std::string css = ".h{display:none}.s{display:block}"
                          ".b{font-weight:bold}.n{font-weight:normal}";
  const char *orders[][2] = {{"h s", "s h"}, {"b n", "n b"}};
  const char *winner[] = {"h", "n"};
  for (int i = 0; i < 2; ++i)
    for (int j = 0; j < 2; ++j)
      ExpectTrue("css opposite: classes of one element keep their precedence",
                 ParseSheets({css}, std::string("<p>a <span class=\"") +
                                        orders[i][j] + "\">w</span> b</p>") ==
                     ParseSheets({css}, std::string("<p>a <span class=\"") +
                                            winner[i] + "\">w</span> b</p>"));
}

// Page text with every style token (and its argument) dropped, keeping
// spaces and newlines, so coloured and plain markup can be compared.
static std::string ParseToPlainSpacing(const char *css, const char *body_html,
                                       int pixel_size = 0,
                                       bool landscape = false) {
  unsigned char orientation = landscape ? 2 : 0;
  TestCtx tc;
  tc.text.landscape = landscape;
  tc.ctx.orientation = &orientation;
  if (pixel_size > 0)
    tc.text.SetPixelSize((u8)pixel_size);
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  if (pixel_size > 0) {
    p.base_font_size_px = (u8)pixel_size;
    p.coalesce_text_segments = true; // as the EPUB parser does
  }
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  const std::string html = std::string("<html><body>") + body_html + "</body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  std::string out;
  for (int pi = 0; pi < book.GetPageCount(); ++pi) {
    const u32 *b = book.GetPage(pi)->GetBuffer();
    const int n = book.GetPage(pi)->GetLength();
    for (int i = 0; i < n; ++i) {
      if (b[i] == TEXT_COLOR || b[i] == TEXT_BG_COLOR || b[i] == TEXT_FONT_SIZE) {
        ++i;
      } else if (b[i] < 0x80) {
        out.push_back((char)b[i]);
      }
    }
  }
  return out;
}

void TestPublisherColorKeepsSpacing() {
  const char *css = ".c{color:#634182}\n.b{color:#000;background:#000}\n";
  struct Case { const char *name; const char *colored; const char *plain; };
  const Case cases[] = {
      {"trailing space inside span, space after",
       "<p>a <span class=\"c\">shadow </span> next</p>", "<p>a <span>shadow </span> next</p>"},
      {"trailing space inside span, none after",
       "<p><span class=\"c\">shadow </span>next</p>", "<p><span>shadow </span>next</p>"},
      {"space between spans",
       "<p><span class=\"c\">a</span> <span class=\"b\">b</span></p>",
       "<p><span>a</span> <span>b</span></p>"},
      {"punctuation after trailing space",
       "<p>x <span class=\"c\">word </span>.</p>", "<p>x <span>word </span>.</p>"},
      {"comma after trailing space",
       "<p>x <span class=\"b\">word </span>, y</p>", "<p>x <span>word </span>, y</p>"},
      {"coloured span at paragraph end",
       "<p>a <span class=\"c\">end </span></p><p>B</p>", "<p>a <span>end </span></p><p>B</p>"},
      {"coloured paragraphs",
       "<p class=\"c\">A</p><p>B</p>", "<p>A</p><p>B</p>"},
      {"coloured paragraph then plain",
       "<p><span class=\"c\">A</span></p><p>B</p>", "<p><span>A</span></p><p>B</p>"},
      {"coloured span with br",
       "<p><span class=\"c\">A<br/></span>B</p>", "<p><span>A<br/></span>B</p>"},
      {"coloured span between blocks",
       "<div><span class=\"c\">A</span></div><div>B</div>",
       "<div><span>A</span></div><div>B</div>"},
  };
  for (const Case &c : cases) {
    const std::string a = ParseToPlainSpacing(css, c.colored);
    const std::string b = ParseToPlainSpacing(css, c.plain);
    ExpectTrue((std::string("color-spacing: ") + c.name).c_str(), a == b);
    if (a != b)
      printf("  coloured=[%s]\n  plain   =[%s]\n", a.c_str(), b.c_str());
  }
}

static std::string VisibleOnly(const std::string &in) {
  std::string o;
  for (char c : in)
    if (c == ' ' || (c > 32 && c < 127)) o.push_back(c);
  return o;
}

// H10: the space after an inline end tag must survive. The font-size restore
// token ends the buffer with its pixel-size argument, and sizes 9, 10 and 32
// equal '\t', '\n' and ' ', which the trailing-whitespace check mistook for
// the end of a word, so the following space was dropped.
void TestSpaceAfterInlineEndTagKept() {
  const char *tags[] = {"small", "span", "em", "sub", "sup", "i", "b", "big"};
  const char *css = ".para{font-size:small;text-align:left;margin-left:3em}";
  for (int px = 8; px <= 24; ++px) {
    for (const char *tag : tags) {
      char html[200];
      snprintf(html, sizeof(html),
               "<p class=\"para\">En el siglo <%s>XVIII</%s> hasta mediados</p>",
               tag, tag);
      // Landscape: at the larger sizes "hasta" wraps in the portrait column,
      // and the line start tokens would sit between the two words.
      const std::string out =
          VisibleOnly(ParseToPlainSpacing(css, html, px, true));
      if (out.find("XVIII hasta") == std::string::npos)
        printf("  px=%d <%s> got [%s]\n", px, tag, out.c_str());
      ExpectTrue("inline-end-space: space kept after end tag",
                 out.find("XVIII hasta") != std::string::npos);
    }
  }
}

void TestPublisherColorTokens() {
  const char *css =
      ".purple{color:#634182}\n.teal{color:#7bbcb1}\n"
      ".blk{color:#000;background:#000;text-decoration:line-through}\n"
      "p.mirror{color:#7bbcb1}\n";
  ExpectTrue("color: class span emits balanced tokens",
             ParseToColorText(css, "<p>a<span class=\"purple\">b</span>c</p>") ==
             "a[634182b]c");
  ExpectTrue("color: inline style span",
             ParseToColorText(css, "<p>a<span style=\"color:#ff0000\">b</span>c</p>") ==
             "a[ff0000b]c");
  ExpectTrue("color: inline style beats class",
             ParseToColorText(css, "<p>a<span class=\"purple\" style=\"color:red\">b</span>c</p>") ==
             "a[ff0000b]c");
  ExpectTrue("color: nested span restores parent colour",
             ParseToColorText(css,
                 "<p>a<span class=\"purple\">b<span class=\"teal\">c</span>d</span>e</p>") ==
             "a[634182b[7bbcb1c[634182d]e");
  ExpectTrue("color: same colour nested emits no extra tokens",
             ParseToColorText(css,
                 "<p><span class=\"purple\">a<span class=\"purple\">b</span>c</span></p>") ==
             "[634182abc]");
  ExpectTrue("color: block colour is inherited by inline children",
             ParseToColorText(css, "<p class=\"mirror\">a<em>b</em>c</p><p>d</p>") ==
             "[7bbcb1abc]d");
  ExpectTrue("color: black-out span has text colour and background",
             ParseToColorText(css, "<p>a<span class=\"blk\">b</span>c</p>") ==
             "a[000000{000000b]}c" ||
             ParseToColorText(css, "<p>a<span class=\"blk\">b</span>c</p>") ==
             "a[000000{000000b}]c");
  ExpectTrue("color: background is not applied to blocks",
             ParseToColorText(".b{background:#ff0000}", "<p class=\"b\">a</p>") == "a");
  ExpectTrue("color: transparent and inherit mean no colour",
             ParseToColorText("", "<p>a<span style=\"color:inherit\">b</span>"
                                  "<span style=\"color:transparent\">c</span></p>") == "abc");
  ExpectTrue("color: unrelated class adds nothing",
             ParseToColorText(css, "<p>a<span class=\"zzz\">b</span></p>") == "ab");
}

void TestPublisherColorSurvivesPageBreak() {
  std::string body = "<p><span style=\"color:#634182;background:#112233\">";
  for (int i = 0; i < 400; ++i) body += "word ";
  body += "</span></p>";
  int pages = 0;
  const std::string out = ParseToColorText("", body.c_str(), &pages);
  ExpectTrue("color-break: spans several pages", pages >= 2);
  // Every page after the first must re-declare colour and background before text.
  size_t at = 0;
  int segments = 0;
  while ((at = out.find('#', at)) != std::string::npos) {
    ++segments;
    ExpectTrue("color-break: page restores colour",
               out.compare(at + 1, 7, "[634182") == 0 ||
               out.compare(at + 1, 7, "{112233") == 0);
    ++at;
  }
  ExpectTrue("color-break: saw page boundaries", segments >= 1);
}

// Draws a token run on a light or dark page and returns the glyph colours.
struct ColorDrawResult {
  std::vector<Text::RenderedGlyph> glyphs;
  std::vector<Text::FilledRect> fills;
  u16 ink;
};
ColorDrawResult DrawColorTokens(int color_mode, u16 page_bg565, u16 ink565,
                                const std::vector<u32> &tokens) {
  TestCtx tc;
  tc.text.capture_rendered_text = true;
  std::vector<u16> left(400 * 400), right(400 * 400);
  tc.text.screentop = left.data();
  tc.text.screenbottom = right.data();
  tc.text.SetPixelSize(16);
  tc.text.SetColorMode(color_mode);
  tc.text.bgcolor.r = (u8)(((page_bg565 >> 11) & 0x1F) << 3);
  tc.text.bgcolor.g = (u8)(((page_bg565 >> 5) & 0x3F) << 2);
  tc.text.bgcolor.b = (u8)((page_bg565 & 0x1F) << 3);
  Book book(tc.ctx);
  Page page(&book);
  page.SetBuffer(tokens.data(), tokens.size());
  page.Draw(&tc.text);
  ColorDrawResult r;
  r.glyphs = tc.text.rendered_glyphs;
  r.fills = tc.text.filled_rects;
  r.ink = ink565;
  return r;
}

void TestPublisherColorRendering() {
  const u32 F = TEXT_COLOR_FLAG;
  // Light page, black ink: purple is kept, white is replaced by ink, and the
  // colour clears after its span.
  ColorDrawResult r = DrawColorTokens(
      0, 0xFFFF, 0x0000,
      {'a', TEXT_COLOR, F | 0x634182, 'b', TEXT_COLOR, F | 0xFFFFFF, 'c',
       TEXT_COLOR, 0, 'd'});
  ExpectIntEq("render-color: four glyphs", (int)r.glyphs.size(), 4);
  if (r.glyphs.size() != 4) return;
  ExpectFalse("render-color: default glyph uses theme ink", r.glyphs[0].colored);
  ExpectTrue("render-color: purple kept on light page",
             r.glyphs[1].colored && r.glyphs[1].color == 0x6210);
  ExpectTrue("render-color: white falls back to ink on light page",
             r.glyphs[2].colored && r.glyphs[2].color == 0x0000);
  ExpectFalse("render-color: colour cleared after span", r.glyphs[3].colored);

  // Mid tones (teal ~2.2:1, green ~2.5:1 on white) must still show on a light
  // page; the guard only replaces colours that would vanish.
  r = DrawColorTokens(0, 0xFFFF, 0x0000,
                      {TEXT_COLOR, F | 0x7bbcb1, 'a', TEXT_COLOR, F | 0x7eb540,
                       'b'});
  ExpectIntEq("render-color: mid-tone glyphs", (int)r.glyphs.size(), 2);
  if (r.glyphs.size() != 2) return;
  ExpectTrue("render-color: teal kept on light page",
             r.glyphs[0].colored && r.glyphs[0].color != 0x0000);
  ExpectTrue("render-color: green kept on light page",
             r.glyphs[1].colored && r.glyphs[1].color != 0x0000);

  // Dark page, white ink: near-black body colour falls back to ink.
  r = DrawColorTokens(1, 0x0000, 0xFFFF,
                      {TEXT_COLOR, F | 0x000106, 'a', TEXT_COLOR, F | 0x7bbcb1, 'b'});
  ExpectIntEq("render-color: dark glyphs", (int)r.glyphs.size(), 2);
  if (r.glyphs.size() != 2) return;
  ExpectTrue("render-color: #000106 becomes ink on dark page",
             r.glyphs[0].colored && r.glyphs[0].color == 0xFFFF);
  ExpectTrue("render-color: teal stays teal on dark page",
             r.glyphs[1].colored && r.glyphs[1].color != 0xFFFF);

  // Black-out: black on black bar stays hidden on a light page and the bar is
  // drawn in the page ink on a dark page so it remains visible.
  r = DrawColorTokens(0, 0xFFFF, 0x0000,
                      {'a', TEXT_COLOR, F, TEXT_BG_COLOR, F, 'b', 'c',
                       TEXT_COLOR, 0, TEXT_BG_COLOR, 0, 'd'});
  ExpectIntEq("render-bg: glyph count", (int)r.glyphs.size(), 4);
  ExpectIntEq("render-bg: bar per covered glyph", (int)r.fills.size(), 2);
  if (r.glyphs.size() == 4 && r.fills.size() == 2) {
    ExpectTrue("render-bg: covered text drawn in bar colour",
               r.glyphs[1].colored && r.glyphs[1].color == r.fills[0].color &&
               r.fills[0].color == 0x0000);
    ExpectFalse("render-bg: text after span back to ink", r.glyphs[3].colored);
    ExpectTrue("render-bg: bar spans glyph advance",
               r.fills[0].x1 - r.fills[0].x0 == r.glyphs[1].width);
  }
  r = DrawColorTokens(1, 0x0000, 0xFFFF,
                      {TEXT_COLOR, F, TEXT_BG_COLOR, F, 'b'});
  ExpectIntEq("render-bg-dark: one bar", (int)r.fills.size(), 1);
  if (r.fills.size() == 1)
    ExpectTrue("render-bg-dark: redaction bar uses ink so it stays visible",
               r.fills[0].color == 0xFFFF && r.glyphs[0].color == 0xFFFF);

  // A pale highlight that is nearly the page colour is dropped, not inked.
  r = DrawColorTokens(0, 0xFFFF, 0x0000,
                      {TEXT_BG_COLOR, F | 0xFFFF99, 'a'});
  ExpectIntEq("render-bg: pale highlight draws no bar", (int)r.fills.size(), 0);
  ExpectFalse("render-bg: pale highlight keeps ink", r.glyphs[0].colored);
  // A dark bar with no text colour gets a readable glyph colour.
  r = DrawColorTokens(0, 0xFFFF, 0x0000,
                      {TEXT_BG_COLOR, F | 0x202020, 'a'});
  ExpectIntEq("render-bg: dark bar drawn", (int)r.fills.size(), 1);
  ExpectTrue("render-bg: dark bar gets white glyph",
             r.glyphs[0].colored && r.glyphs[0].color == 0xFFFF);
}

// Issue #180 inside tables: <br> and bold survive cell capture.
void TestTableCellKeepsBreaksAndBold() {
  const char *css = ".test1 { display: block; }\n.test8 { font-weight: bold; }\n"
                    ".ital { font-style: italic; }";
  const std::string out = ParseToTokenText(
      css,
      "<table class=\"table_\"><tbody><tr><td><p class=\"block_11\">"
      "<b class=\"test8\">Name:</b> Celio. <br class=\"test1\"/> "
      "<span class=\"test8\">Age:</span> 19. <br class=\"test1\"/> "
      "<strong>Sex:</strong> <em>M</em> <span class=\"ital\">x</span>"
      "</p></td></tr></tbody></table><p>tail</p>");
  ExpectTrue("table-br: bold name label", out.find("<B>Name:</B> Celio.|") != std::string::npos);
  ExpectTrue("table-br: class bold age label on its own line",
             out.find("|<B>Age:</B> 19.|") != std::string::npos);
  ExpectTrue("table-br: strong and em markers",
             out.find("<B>Sex:</B>") != std::string::npos);
  ExpectTrue("table-br: nested bold does not double markers",
             ParseToTokenText(css, "<table><tr><td><b>a<b>b</b></b></td></tr></table>")
                 .find("<B>ab</B>") != std::string::npos);
  ExpectTrue("table-br: cell with only empty emphasis stays empty",
             ParseToTokenText(css, "<table><tr><td><b> </b></td></tr></table><p>z</p>")
                 .find("<B>") == std::string::npos);
  ExpectTrue("table-br: source newline is a space, not a break",
             ParseToTokenText(css, "<table><tr><td>one\ntwo</td></tr></table>")
                 .find("one two") != std::string::npos);
}

// Issue #138: tokens that carry paragraph alignment as letters (J/L/C/R), a
// soft wrap as '~' and linefeeds as '|'. Text is reduced to its first letter
// of each word so wrapped lines stay short.
std::string AlignTokens(const char *css, const char *body_html, int mode) {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  tc.text_align_mode = mode;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  const std::string html = std::string("<html><body>") + body_html + "</body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  std::string out;
  for (int pi = 0; pi < book.GetPageCount(); ++pi) {
    const u32 *b = book.GetPage(pi)->GetBuffer();
    const int n = book.GetPage(pi)->GetLength();
    for (int i = 0; i < n; ++i) {
      switch (b[i]) {
      case TEXT_PARAGRAPH_JUSTIFY: out += "J"; break;
      case TEXT_PARAGRAPH_LEFT: out += "L"; break;
      case TEXT_PARAGRAPH_CENTER: out += "C"; break;
      case TEXT_PARAGRAPH_RIGHT: out += "R"; break;
      case TEXT_SOFT_WRAP: out += "~"; break;
      case '\n': out += "|"; break;
      default:
        if (b[i] >= 'a' && b[i] <= 'z') out.push_back((char)b[i]);
      }
    }
  }
  return out;
}

static std::string LongText() {
  std::string t;
  for (int i = 0; i < 40; ++i)
    t += "word ";
  return t;
}

static int Count(const std::string &s, char c) {
  int n = 0;
  for (char x : s) n += (x == c);
  return n;
}

void TestJustifyMarkersAndSoftWraps() {
  const char *css = "p { text-align: justify; } .c { text-align: center; }";
  const std::string para = "<p>" + LongText() + "</p>";
  const std::string editorial = AlignTokens(css, para.c_str(), 0);
  ExpectTrue("justify css emits the justify marker in editorial mode",
             editorial.find('J') != std::string::npos);
  ExpectTrue("justified paragraph wraps onto several lines", Count(editorial, '~') >= 2);
  // Every soft wrap is directly followed by its linefeed.
  bool paired = true;
  for (size_t i = 0; i < editorial.size(); ++i)
    if (editorial[i] == '~' && (i + 1 >= editorial.size() || editorial[i + 1] != '|'))
      paired = false;
  ExpectTrue("soft wrap marker sits right before its linefeed", paired);
  // The final line of the paragraph ends in a hard linefeed, not a soft wrap.
  ExpectTrue("last line is not marked as soft wrapped",
             editorial.rfind('~') < editorial.rfind("word") &&
                 editorial.find('|', editorial.rfind('~') + 2) == std::string::npos);

  const std::string left = AlignTokens(css, para.c_str(), 1);
  ExpectTrue("forced left removes justify marker and soft wraps",
             left.find('J') == std::string::npos && left.find('~') == std::string::npos);

  const std::string plain_css = "";
  const std::string plain_left = AlignTokens(plain_css.c_str(), para.c_str(), 1);
  ExpectTrue("forced left on an unaligned book has no soft wraps",
             plain_left.find('~') == std::string::npos);
  const std::string plain_editorial = AlignTokens(plain_css.c_str(), para.c_str(), 0);
  ExpectTrue("editorial mode leaves unaligned text unjustified",
             plain_editorial.find('J') == std::string::npos &&
                 plain_editorial.find('~') == std::string::npos);
  const std::string forced = AlignTokens(plain_css.c_str(), para.c_str(), 2);
  ExpectTrue("forced justify justifies unaligned body text",
             forced.find('J') != std::string::npos && Count(forced, '~') >= 2);
}

void TestForcedModesKeepAuthorCenterAndRight() {
  const char *css = ".c { text-align: center; } .r { text-align: right; }";
  const std::string html = "<p class=\"c\">" + LongText() + "</p><p class=\"r\">" + LongText() + "</p>";
  for (int mode = 1; mode <= 2; ++mode) {
    const std::string out = AlignTokens(css, html.c_str(), mode);
    ExpectTrue("author center survives a forced mode", out.find('C') != std::string::npos);
    ExpectTrue("author right survives a forced mode", out.find('R') != std::string::npos);
    ExpectTrue("centered/right blocks are never soft wrapped for justification",
               mode == 1 || out.find('~') == std::string::npos);
  }
}

void TestForcedJustifyHeadingsAndBr() {
  const std::string html = "<h2>" + LongText() + "</h2><p>one<br/>two</p>";
  const std::string out = AlignTokens("", html.c_str(), 2);
  ExpectTrue("forced justify leaves a heading left aligned",
             out.find("Lword") != std::string::npos);
  const std::string heading_html = "<h2>" + LongText() + "</h2>";
  const std::string css_heading = AlignTokens(
      "h2 { text-align: justify; }", heading_html.c_str(), 0);
  ExpectTrue("editorial keeps an author's justified heading",
             css_heading.find('J') != std::string::npos);
  const std::string left_heading = AlignTokens(
      "h2 { text-align: justify; }", heading_html.c_str(), 1);
  ExpectTrue("forced left removes an author's justified heading",
             left_heading.find('J') == std::string::npos &&
                 left_heading.find('~') == std::string::npos);
  const std::string para = AlignTokens("", "<p>one<br/>two</p>", 2);
  ExpectTrue("a <br> linefeed is hard: no soft wrap before it", para.find('~') == std::string::npos);
}

std::vector<u32> RawTokens(const char *css, const char *body_html) {
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  const std::string html = std::string("<html><body>") + body_html + "</body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  std::vector<u32> out;
  for (int pi = 0; pi < book.GetPageCount(); ++pi) {
    const u32 *b = book.GetPage(pi)->GetBuffer();
    out.insert(out.end(), b, b + book.GetPage(pi)->GetLength());
  }
  return out;
}

// Regression (#189): CSS like `.noteref{vertical-align:super;font-size:smaller}`
// makes the parser emit FONT_SIZE(small), SCRIPT_ON, text, FONT_SIZE(base),
// SCRIPT_OFF. Text after the script span must be drawn at the base size.
void TestScriptSpanWithFontSizeRestoresBaseSize() {
  struct Case { const char *name; u32 on, off; } cases[] = {
      {"sup", TEXT_SUPERSCRIPT_ON, TEXT_SUPERSCRIPT_OFF},
      {"sub", TEXT_SUBSCRIPT_ON, TEXT_SUBSCRIPT_OFF}};
  for (const Case &cs : cases) {
    TestCtx tc;
    tc.text.capture_rendered_text = true;
    std::vector<u16> left(400 * 400), right(400 * 400);
    tc.text.screentop = left.data();
    tc.text.screenbottom = right.data();
    tc.text.SetPixelSize(16);
    Book book(tc.ctx);
    Page page(&book);
    const u32 tokens[] = {'A',
                          TEXT_FONT_SIZE, 13, cs.on, '1',
                          TEXT_FONT_SIZE, 16, cs.off, 'B'};
    page.SetBuffer(tokens, sizeof(tokens) / sizeof(tokens[0]));
    page.Draw(&tc.text);
    char label[96];
    ExpectIntEq("script-span: three glyphs", (int)tc.text.rendered_glyphs.size(), 3);
    if (tc.text.rendered_glyphs.size() != 3) return;
    snprintf(label, sizeof(label), "script-span-%s: text before span at base", cs.name);
    ExpectIntEq(label, tc.text.rendered_glyphs[0].height, 16);
    snprintf(label, sizeof(label), "script-span-%s: script text is shrunk", cs.name);
    ExpectTrue(label, tc.text.rendered_glyphs[1].height < 16);
    snprintf(label, sizeof(label), "script-span-%s: text after span at base", cs.name);
    ExpectIntEq(label, tc.text.rendered_glyphs[2].height, 16);
    snprintf(label, sizeof(label), "script-span-%s: size restored after draw", cs.name);
    ExpectIntEq(label, (int)tc.text.GetPixelSize(), 16);
  }
}

// Publisher sheets often carry "sub, sup { font-size: 75% }". The renderer
// already shrinks scripts, so that size replaces ours instead of shrinking the
// text twice, and a line that wraps at the script keeps its full height.
void TestPublisherFontSizeDoesNotShrinkScriptsTwice() {
  const char *css = "sub,sup{font-size:75%}"
                    ".ref{vertical-align:super;font-size:75%}"
                    ".note{font-size:75%}";
  const struct { const char *name, *markup, *plain; } cases[] = {
      {"sub element", "log<sub>a</sub>b", "log<sub>a</sub>b"},
      {"sup element", "log<sup>a</sup>b", "log<sup>a</sup>b"},
      {"inline style", "log<sub style=\"font-size:60%\">a</sub>b",
       "log<sub>a</sub>b"},
      {"superscript class", "log<span class=\"ref\">a</span>b",
       "log<span style=\"vertical-align:super\">a</span>b"}};
  for (const auto &c : cases) {
    const std::string html = std::string("<p>") + c.markup + "</p>";
    const std::string plain = std::string("<p>") + c.plain + "</p>";
    ExpectTrue(c.name, RawTokens(css, html.c_str()) ==
                           RawTokens("", plain.c_str()));
  }
  ExpectTrue("plain small text keeps the publisher size",
             RawTokens(css, "<p>a<span class=\"note\">b</span></p>") !=
                 RawTokens("", "<p>a<span>b</span></p>"));
}

// A line that changes size is placed by the width it is drawn with.
void TestAlignedLinesMeasureEachLetterSize() {
  struct Case { const char *name; u32 align; int glyphs; };
  const Case cases[] = {{"centred", TEXT_PARAGRAPH_CENTER, 6},
                        {"right", TEXT_PARAGRAPH_RIGHT, 6},
                        {"justified", TEXT_PARAGRAPH_JUSTIFY, 7}};
  for (const Case &c : cases) {
    TestCtx tc;
    tc.text.capture_rendered_text = true;
    std::vector<u16> left(400 * 400), right(400 * 400);
    tc.text.screentop = left.data();
    tc.text.screenbottom = right.data();
    tc.text.SetPixelSize(14);
    Book book(tc.ctx);
    Page page(&book);
    std::vector<u32> tokens = {c.align, 'a', 'b', TEXT_FONT_SIZE, 28, ' ',
                               'c', 'd', TEXT_FONT_SIZE, 14, 'e'};
    if (c.align == TEXT_PARAGRAPH_JUSTIFY) {
      tokens.push_back(TEXT_SOFT_WRAP);
      tokens.push_back('\n');
      tokens.push_back('f');
    }
    tokens.push_back('\n');
    page.SetBuffer(tokens.data(), (int)tokens.size());
    page.Draw(&tc.text);
    const std::string label = std::string("mixed sizes ") + c.name;
    const auto &g = tc.text.rendered_glyphs;
    ExpectTrue((label + " glyphs").c_str(), (int)g.size() >= c.glyphs);
    if ((int)g.size() < c.glyphs) continue;
    // a b are 8 wide, the space and c d 16, e 8: the line is 72 wide.
    const int begin = tc.text.margin.left;
    const int end = tc.text.LogicalWidth() - tc.text.margin.right;
    const int first = g[0].x, last = g[5].x + g[5].width;
    if (c.align == TEXT_PARAGRAPH_CENTER)
      ExpectIntEq((label + " start").c_str(), first,
                  begin + (end - begin - 72) / 2);
    else if (c.align == TEXT_PARAGRAPH_RIGHT)
      ExpectIntEq((label + " end").c_str(), last, end);
    else {
      ExpectIntEq((label + " start").c_str(), first, begin);
      ExpectIntEq((label + " end").c_str(), last, end - 2);
    }
  }
}

// Regression (#195): in a narrow column a soft-wrapped justified line can
// have far more slack than a normal space. It must still reach the right edge
// instead of dropping back to left alignment in the middle of the paragraph.
void TestJustifiedLineWithLargeSlackReachesRightEdge() {
  TestCtx tc;
  tc.text.capture_rendered_text = true;
  std::vector<u16> left(400 * 400), right(400 * 400);
  tc.text.screentop = left.data();
  tc.text.screenbottom = right.data();
  tc.text.SetPixelSize(14);
  Book book(tc.ctx);
  Page page(&book);
  const u32 tokens[] = {TEXT_PARAGRAPH_JUSTIFY, 'a', 'b', ' ', 'c', 'd',
                        TEXT_SOFT_WRAP, '\n', 'e', 'f', '\n'};
  page.SetBuffer(tokens, sizeof(tokens) / sizeof(tokens[0]));
  page.Draw(&tc.text);
  // Glyph capture includes the space: a b ' ' c d e f.
  ExpectIntEq("wide-justify: seven glyphs", (int)tc.text.rendered_glyphs.size(), 7);
  if (tc.text.rendered_glyphs.size() != 7) return;
  const Text::RenderedGlyph &a = tc.text.rendered_glyphs[0];
  const Text::RenderedGlyph &d = tc.text.rendered_glyphs[4];
  ExpectIntEq("wide-justify: line starts at the margin", a.x, tc.text.margin.left);
  // Same right edge the parser wraps at: logical width - margin - 2px guard.
  ExpectIntEq("wide-justify: last word ends at the right edge", d.x + d.width,
              tc.text.LogicalWidth() - tc.text.margin.right - 2);
}

// Regression (#197): moving "pantalla" to the second line on a narrow screen
// reduces its oversized word gap without adding a line.
void TestCompleteJustifiedParagraphBalancesWordGaps() {
  const std::string html =
      "<html><body><p style=\"text-align:justify\">la lectura en una pantalla "
      "estrecha puede transformarse en una aventura</p></body></html>";
  for (bool coalesce : {false, true}) {
    TestCtx tc;
    tc.paragraph_spacing = 0;
    tc.text.display.width = 240;
    tc.text.SetPixelSize(14);
    tc.text.capture_rendered_text = true;
    std::vector<u16> left(400 * 400), right(400 * 400);
    tc.text.screentop = left.data();
    tc.text.screenbottom = right.data();
    Book book(tc.ctx);
    parsedata_t p = MakeParseData(tc, book);
    p.coalesce_text_segments = coalesce;
    ExpectTrue("balance: parse ok",
               xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
    ExpectIntEq("balance: one page", book.GetPageCount(), 1);
    book.GetPage(0)->Draw(&tc.text);

    std::vector<std::string> lines;
    int widest_extra = 0;
    const Text::RenderedGlyph *prev = nullptr;
    for (const Text::RenderedGlyph &g : tc.text.rendered_glyphs) {
      if (!prev || g.y != prev->y || g.screen != prev->screen) {
        lines.push_back(std::string());
      } else if (prev->codepoint == ' ' && g.codepoint != ' ') {
        const int extra = g.x - prev->x - prev->width;
        if (extra > widest_extra)
          widest_extra = extra;
      }
      if (!lines.back().empty() || g.codepoint != ' ')
        lines.back() += static_cast<char>(g.codepoint);
      prev = &g;
    }
    for (std::string &line : lines)
      line.erase(line.find_last_not_of(' ') + 1);

    const std::vector<std::string> expected = coalesce
        ? std::vector<std::string>{"la lectura en una", "pantalla estrecha puede",
                                   "transformarse en una", "aventura"}
        : std::vector<std::string>{"la lectura en una pantalla", "estrecha puede",
                                   "transformarse en una", "aventura"};
    ExpectTrue(coalesce ? "balance: complete paragraph's visual line breaks"
                        : "balance: streamed paragraph's visual line breaks",
               lines == expected);
    // At 8 px per glyph, the streamed second line has one 102 px stretch.
    // With balanced lines, the third line has the widest stretch (27 px).
    ExpectIntEq("balance: widest added space", widest_extra,
                coalesce ? 27 : 102);
  }
}

// Plain <sup> (script flag before FONT_SIZE) and a stray OFF must not leak.
void TestScriptTokensStayBalanced() {
  TestCtx tc;
  tc.text.capture_rendered_text = true;
  std::vector<u16> left(400 * 400), right(400 * 400);
  tc.text.screentop = left.data();
  tc.text.screenbottom = right.data();
  tc.text.SetPixelSize(16);
  Book book(tc.ctx);
  Page page(&book);
  const u32 tokens[] = {TEXT_SUPERSCRIPT_OFF, 'A', TEXT_SUPERSCRIPT_ON, '1',
                        TEXT_SUPERSCRIPT_OFF, 'B'};
  page.SetBuffer(tokens, sizeof(tokens) / sizeof(tokens[0]));
  page.Draw(&tc.text);
  ExpectIntEq("script-balanced: three glyphs", (int)tc.text.rendered_glyphs.size(), 3);
  if (tc.text.rendered_glyphs.size() != 3) return;
  ExpectIntEq("script-balanced: stray OFF keeps size", tc.text.rendered_glyphs[0].height, 16);
  ExpectIntEq("script-balanced: text after sup at base", tc.text.rendered_glyphs[2].height, 16);
}

// Regression (#189): <rt> shrinks the font, but the generic CSS inline pass
// used to zero its restore slot, so text after </ruby> stayed annotation-sized.
void TestRubyAnnotationRestoresBaseSize() {
  TestCtx tc;
  Book book(tc.ctx);
  tc.text.SetPixelSize(14);
  parsedata_t p = MakeParseData(tc, book);
  const std::string html =
      "<html><body><p><ruby>Base<rt>rt</rt></ruby> after</p></body></html>";
  ExpectTrue("ruby-restore: parse ok",
             xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
  ExpectTrue("ruby-restore: page produced", book.GetPageCount() > 0);
  if (book.GetPageCount() == 0) return;
  const u32 *buf = book.GetPage(0)->GetBuffer();
  const int len = book.GetPage(0)->GetLength();
  std::vector<u32> sizes;
  for (int i = 0; i + 1 < len; ++i)
    if (buf[i] == TEXT_FONT_SIZE) sizes.push_back(buf[i + 1]);
  ExpectTrue("ruby-restore: shrink then restore tokens", sizes.size() >= 2);
  if (sizes.size() >= 2)
    ExpectIntEq("ruby-restore: last size token is base", (int)sizes.back(), 14);
  ExpectIntEq("ruby-restore: parser size back at base", (int)tc.text.GetPixelSize(), 14);
}

// Regression (#189): a table skips the CSS inline pass, so it used to keep the
// font-size slot left by the previous sibling <p style="font-size:70%"> at the
// same depth. Page-break style restore then re-emitted that stale size.
void TestTableDoesNotInheritSiblingFontSize() {
  TestCtx tc;
  Book book(tc.ctx);
  tc.text.SetPixelSize(14);
  parsedata_t p = MakeParseData(tc, book);
  std::string html =
      "<html><body><div><p style=\"font-size:70%\">intro</p><table>";
  for (int i = 0; i < 60; ++i) html += "<tr><td>cell</td></tr>";
  html += "</table><p>after</p></div></body></html>";
  ExpectTrue("table-stale: parse ok",
             xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
  ExpectTrue("table-stale: crosses a page", book.GetPageCount() >= 2);
  // The only legitimate size token is the 70% intro paragraph on page 0.
  for (unsigned pg = 1; pg < book.GetPageCount(); ++pg) {
    const u32 *buf = book.GetPage(pg)->GetBuffer();
    const int len = book.GetPage(pg)->GetLength();
    ExpectFalse("table-stale: no stale font size on later pages",
                BufContains(buf, len, TEXT_FONT_SIZE));
  }
}

// Regression (#189): footnote markup from a real InDesign export. The
// superscript class carries font-size and vertical-align, wraps <a>, and a
// self-closing empty span with the same class follows. Text after the number
// must be drawn at the base size.
static int FinalFontSizeAfterText(const char *css, const char *body, int *base_out) {
  int base = 0;
  TestCtx tc;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
  const std::string html = std::string("<html><body>") + body + "</body></html>";
  base = (int)tc.text.GetPixelSize();
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  int size = base;
  int at_z = -1;
  for (int pi = 0; pi < (int)book.GetPageCount(); ++pi) {
    const u32 *b = book.GetPage(pi)->GetBuffer();
    const int n = book.GetPage(pi)->GetLength();
    for (int i = 0; i < n; ++i) {
      if (b[i] == TEXT_FONT_SIZE && i + 1 < n) { size = (int)b[i + 1]; ++i; }
      else if (b[i] == 'Z') at_z = size;
    }
  }
  *base_out = base;
  return at_z;
}

void TestFootnoteSuperscriptClassRestoresSize() {
  const char *css =
      ".SUP{font-size:0.7em;vertical-align:super}\n.c1{color:#112233}\n"
      ".BO{background-color:#000}\n";
  const char *cases[] = {
      "<p>A<span class=\"SUP c1\"><span><a href=\"#f\" epub:type=\"noteref\">6</a></span></span> ZZ</p>",
      "<p>A<span class=\"SUP c1\"><span><a href=\"#f\" epub:type=\"noteref\">6</a></span></span>"
      "<span class=\"SUP c1\"/> ZZ</p>",
      "<p><span class=\"BO c1\"><span>xxxx6</span></span><span class=\"SUP c1\"><span>"
      "<a href=\"#f\">6</a></span></span><span class=\"SUP c1\"/><span> ZZ</span></p>",
      "<p>A<a href=\"#f\"><span class=\"SUP\">6</span></a> ZZ</p>",
      "<p>A<a href=\"#f\" class=\"SUP\">6</a> ZZ</p>",
  };
  int n = 0;
  for (const char *html : cases) {
    char label[64];
    snprintf(label, sizeof(label), "footnote-size: case %d restores base", n++);
    int base = 0;
    const int z = FinalFontSizeAfterText(css, html, &base);
    ExpectIntEq(label, z, base);
  }
}


// Widow/orphan control: build many paragraphs of 2..9 lines, flatten the pages
// into screens, and check that no paragraph leaves a single line at the bottom
// of a screen (orphan) or a single continuation line at the top (widow).
void TestParagraphsNeverLeaveWidowsOrOrphans() {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  p.coalesce_text_segments = true;
  std::string html = "<html><body>";
  const char *words[] = {"alpha", "bravo", "charlie", "delta", "echo",
                         "foxtrot", "golf", "hotel", "india", "juliet"};
  for (int para = 0; para < 120; ++para) {
    html += "<p>P" + std::to_string(para);
    const int count = 6 + (para * 7) % 52; // 2..9 lines of ~7 words
    for (int w = 0; w < count; ++w) {
      html += " ";
      html += words[(para + w * 3) % 10];
    }
    html += " END" + std::to_string(para) + "</p>";
  }
  html += "</body></html>";
  xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  ExpectTrue("widow-orphan: pages produced", book.GetPageCount() > 3);

  // Flatten into screens of lines.
  std::vector<std::vector<std::string> > screens(1);
  screens.back().push_back(std::string());
  for (int pi = 0; pi < book.GetPageCount(); ++pi) {
    if (pi > 0) {
      screens.push_back(std::vector<std::string>(1));
    }
    const u32 *b = book.GetPage(pi)->GetBuffer();
    const int n = book.GetPage(pi)->GetLength();
    for (int i = 0; i < n; ++i) {
      const u32 c = b[i];
      if (c == TEXT_SCREEN_BREAK) {
        screens.push_back(std::vector<std::string>(1));
      } else if (c == '\n') {
        screens.back().push_back(std::string());
      } else if (c == TEXT_LINE_START_X || c == TEXT_FONT_SIZE ||
                 c == TEXT_COLOR || c == TEXT_BG_COLOR || c == TEXT_LINK_START ||
                 c == TEXT_UNDERLINE_STYLE) {
        ++i;
      } else if (c == TEXT_IMAGE_PLAN) {
        i += 3;
      } else if (c >= 32 && c < 127) {
        screens.back().back().push_back((char)c);
      }
    }
  }
  int checked = 0, violations = 0;
  for (size_t sc = 0; sc < screens.size(); ++sc) {
    std::vector<std::string> lines;
    for (size_t l = 0; l < screens[sc].size(); ++l)
      if (screens[sc][l].find_first_not_of(' ') != std::string::npos)
        lines.push_back(screens[sc][l]);
    if (lines.empty())
      continue;
    // Widow: the screen opens with the last line of a paragraph that started
    // earlier (END<n> present, no P<n> start on this screen).
    bool first_has_end = lines[0].find("END") != std::string::npos;
    size_t run = 0; // lines before the first paragraph start on this screen
    while (run < lines.size() && lines[run].find(" P") == std::string::npos &&
           lines[run].compare(0, 1, "P") != 0)
      ++run;
    const bool continuation_only_one = first_has_end && run == 1;
    if (sc > 0 && continuation_only_one) {
      ++violations;
      fprintf(stderr, "widow at screen %zu: '%s'\n", sc, lines[0].c_str());
    }
    // Orphan: the last line of the screen starts a paragraph that does not end
    // on this screen.
    const std::string &last = lines.back();
    const bool starts = last.compare(0, 1, "P") == 0;
    const bool ends = last.find("END") != std::string::npos;
    if (sc + 1 < screens.size() && starts && !ends) {
      ++violations;
      fprintf(stderr, "orphan at screen %zu: '%s'\n", sc, last.c_str());
    }
    ++checked;
  }
  ExpectTrue("widow-orphan: screens inspected", checked >= 4);
  ExpectIntEq("widow-orphan: no single-line paragraph pieces", violations, 0);
}


// Footnotes: the anchor handler marks note references, and the note text can be
// recovered from the real token stream of the page that holds the note.
void ParseFootnoteHtml(const char *link_attrs, std::string *stored_href,
                       std::string *label, std::string *note) {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  p.docpath = "OEBPS/ch.xhtml";
  const std::string html =
      std::string("<html xmlns:epub=\"http://www.idpf.org/2007/ops\"><body>"
                  "<p>Body text<sup><a ") + link_attrs +
      " href=\"#fn1\">1</a></sup> continues.</p>"
      "<aside id=\"fn1\" epub:type=\"footnote\"><p><i>1.</i> The note text, "
      "with <b>styling</b> inside.</p></aside></body></html>";
  xml_parse_utils::XmlParseResult r =
      xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
  ExpectTrue("footnote: parse ok", r.ok);
  ExpectTrue("footnote: page produced", book.GetPageCount() > 0);
  ExpectIntEq("footnote: one link href", (int)book.GetInlineLinkHrefCount(), 1);
  *stored_href = *book.GetInlineLinkHref(1);

  const u32 *buf = book.GetPage(0)->GetBuffer();
  const int len = book.GetPage(0)->GetLength();
  size_t glyph = 0;
  for (int i = 0; i + 2 < len; ++i)
    if (buf[i] == TEXT_LINK_START) {
      glyph = (size_t)i + 2;
      break;
    }
  ExpectTrue("footnote: link start found", glyph != 0);
  std::vector<uint32_t> l, n;
  footnote_utils::ExtractLinkLabel(buf, (size_t)len, glyph, &l);
  for (size_t i = 0; i < l.size(); ++i)
    label->push_back((char)l[i]);
  footnote_utils::ExtractNote(buf, (size_t)len, l,
                              footnote_utils::IsMarkedNoteHref(*stored_href), &n);
  for (size_t i = 0; i < n.size(); ++i)
    note->push_back((char)n[i]);
}

void TestFootnoteReferenceMarkedAndExtracted() {
  std::string href, label, note;
  ParseFootnoteHtml("epub:type=\"noteref\"", &href, &label, &note);
  ExpectTrue("footnote: noteref href is marked",
             footnote_utils::IsMarkedNoteHref(href));
  ExpectTrue("footnote: marker stripped href resolves",
             footnote_utils::StripNoteMarker(href) == "OEBPS/ch.xhtml#fn1");
  ExpectTrue("footnote: label from real tokens", label == "1");
  ExpectTrue("footnote: note text from real tokens",
             note == "1. The note text, with styling inside.");

  href.clear(); label.clear(); note.clear();
  ParseFootnoteHtml("class=\"x\"", &href, &label, &note);
  ExpectFalse("footnote: plain link stays unmarked",
              footnote_utils::IsMarkedNoteHref(href));
  ExpectTrue("footnote: heuristic still finds the note",
             note == "1. The note text, with styling inside.");
}

// Parses and draws a document the way the reader does.
struct DrawnHtml {
  TestCtx tc;
  u16 left, right;
  int pages;
  const char *language = "";
  // Every drawn row, left to right, and where it starts and ends.
  struct Row { std::u32string text; int x0, x1; };
  std::vector<Row> rows;
  int overlaps = 0;
  void CollectRows(size_t first) {
    std::map<std::pair<u16 *, int>, std::vector<Text::RenderedGlyph> > lines;
    for (size_t i = first; i < tc.text.rendered_glyphs.size(); i++) {
      const Text::RenderedGlyph &g = tc.text.rendered_glyphs[i];
      lines[std::make_pair(g.screen == &left ? &left : &right, g.y)].push_back(g);
    }
    for (auto &line : lines) {
      std::vector<Text::RenderedGlyph> &g = line.second;
      std::stable_sort(g.begin(), g.end(),
                       [](const Text::RenderedGlyph &a,
                          const Text::RenderedGlyph &b) { return a.x < b.x; });
      Row row = {std::u32string(), 0, 0};
      for (size_t i = 0; i < g.size(); i++) {
        if (i && g[i].x < g[i - 1].x + g[i - 1].width)
          overlaps++;
        if (g[i].codepoint == ' ' && row.text.empty())
          continue;
        if (row.text.empty())
          row.x0 = g[i].x;
        row.text += (char32_t)g[i].codepoint;
        if (g[i].codepoint != ' ')
          row.x1 = g[i].x + g[i].width;
      }
      while (!row.text.empty() && row.text.back() == ' ')
        row.text.pop_back();
      if (!row.text.empty())
        rows.push_back(row);
    }
  }
  DrawnHtml() : left(0), right(0), pages(0) {
    tc.paragraph_spacing = 0;
    tc.text.capture_rendered_text = true;
    tc.text.screentop = &left;
    tc.text.screenbottom = &right;
  }
  void Run(const char *css, const std::string &body) {
    Book book(tc.ctx);
    book.SetLanguage(language);
    parsedata_t p = MakeParseData(tc, book);
    p.pen.y = tc.text.margin.top + tc.text.GetHeight();
    p.base_font_size_px = (u8)tc.text.GetHeight();
    p.coalesce_text_segments = true;
    epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
    const std::string html = "<html><body>" + body + "</body></html>";
    ExpectTrue("drawn html parses",
               xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
    pages = book.GetPageCount();
    for (int i = 0; i < pages; i++) {
      tc.text.screen = tc.text.screentop;
      const size_t first = tc.text.rendered_glyphs.size();
      book.GetPage(i)->Draw(&tc.text);
      CollectRows(first);
    }
  }
  const Text::RenderedGlyph *Find(u32 codepoint) const {
    for (size_t i = 0; i < tc.text.rendered_glyphs.size(); i++)
      if (tc.text.rendered_glyphs[i].codepoint == codepoint)
        return &tc.text.rendered_glyphs[i];
    return nullptr;
  }
};

// A paragraph justified only by the reader's setting stays justified when it
// continues on the next page.
void TestForcedJustifySurvivesPageBreak() {
  std::string text;
  for (int i = 0; i < 40; ++i)
    text += LongText();
  for (int mode = 1; mode <= 2; ++mode) {
    TestCtx tc;
    tc.paragraph_spacing = 0;
    tc.text_align_mode = mode;
    Book book(tc.ctx);
    parsedata_t p = MakeParseData(tc, book);
    const char *css = mode == 1 ? "p { text-align: justify; }" : "";
    epub_css_class_map::ParseCssIntoClassMap(css, strlen(css), &p.css_class_map);
    xml_parse_utils::ParseXmlString(
        "<html><body><p>" + text + "</p></body></html>", MakeXmlOpts(&p));
    ExpectTrue("long paragraph spans pages", book.GetPageCount() >= 3);
    const u32 wanted = mode == 1 ? TEXT_PARAGRAPH_LEFT : TEXT_PARAGRAPH_JUSTIFY;
    const u32 unwanted = mode == 1 ? TEXT_PARAGRAPH_JUSTIFY : TEXT_PARAGRAPH_LEFT;
    for (int i = 1; i < book.GetPageCount(); ++i) {
      const u32 *b = book.GetPage(i)->GetBuffer();
      const int n = book.GetPage(i)->GetLength();
      ExpectTrue("continued page restores the reader's alignment",
                 BufContains(b, n, wanted));
      ExpectFalse("continued page does not fall back to the book's alignment",
                  BufContains(b, n, unwanted));
    }
  }
}

// One Hebrew word inside an English paragraph must not push it to the right.
void TestLtrParagraphWithRtlWordStaysLeft() {
  DrawnHtml d;
  d.Run("", "<p>Qx \xD7\xA9\xD7\x9C z</p>");
  const Text::RenderedGlyph *q = d.Find('Q'), *z = d.Find('z');
  ExpectTrue("mixed paragraph is drawn", q && z);
  ExpectIntEq("mixed LTR paragraph starts at the left margin", q->x,
              d.tc.text.margin.left);
  ExpectIntEq("mixed LTR paragraph keeps one line", z->y, q->y);
  ExpectTrue("mixed LTR paragraph reads left to right", z->x > q->x);

  // Text before and after the fragment that holds the word stays on its line.
  DrawnHtml inl;
  inl.Run("", "<p><b>Q</b> a \xD7\xA9\xD7\x9C b <b>z</b></p>");
  q = inl.Find('Q');
  z = inl.Find('z');
  const Text::RenderedGlyph *a = inl.Find('a'), *b = inl.Find('b');
  ExpectTrue("inline mixed paragraph is drawn", q && z && a && b);
  const int adv = inl.tc.text.GetAdvance('A');
  ExpectIntEq("inline mixed text continues the line", a->y, q->y);
  ExpectIntEq("inline mixed text keeps the space before", a->x, q->x + 2 * adv);
  ExpectIntEq("inline mixed text keeps the space after", z->x, b->x + 2 * adv);

  // Hebrew-first paragraphs keep their right alignment.
  DrawnHtml rtl;
  rtl.Run("", "<p>\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D</p>");
  ExpectTrue("Hebrew paragraph is drawn", !rtl.tc.text.rendered_glyphs.empty());
  const Text::RenderedGlyph &last = rtl.tc.text.rendered_glyphs.back();
  ExpectIntEq("Hebrew paragraph ends at the right margin", last.x + adv,
              rtl.tc.text.LogicalWidthFor(true) - rtl.tc.text.margin.right);
}

#define AB U"\u05D0\u05D1"
#define BA U"\u05D1\u05D0"
#define GD U"\u05D2\u05D3"
#define DG U"\u05D3\u05D2"
#define HV U"\u05D4\u05D5"
#define VH U"\u05D5\u05D4"
#define H_AB "\xD7\x90\xD7\x91"
#define H_GD "\xD7\x92\xD7\x93"
#define H_HV "\xD7\x94\xD7\x95"

// What a paragraph shows, in the order the eye sees it, and on which side.
static void ExpectLine(const std::string &label, const std::string &body,
                       const std::u32string &visual, bool right_side,
                       const char *css = "", const char *language = "") {
  DrawnHtml d;
  d.language = language;
  d.Run(css, body);
  std::string got;
  for (const DrawnHtml::Row &row : d.rows) {
    for (char32_t c : row.text) {
      char hex[12];
      snprintf(hex, sizeof(hex), c < 127 ? "%c" : "<%X>", (unsigned)c);
      got += hex;
    }
    got += '|';
  }
  const bool same = d.rows.size() == 1 && d.rows[0].text == visual;
  ExpectTrue((label + ": order, drawn " + got).c_str(), same);
  ExpectIntEq((label + ": no glyph over another").c_str(), d.overlaps, 0);
  if (!same)
    return;
  if (right_side)
    ExpectIntEq((label + ": ends at the right margin").c_str(), d.rows[0].x1,
                d.tc.text.LogicalWidthFor(true) - d.tc.text.margin.right);
  else
    ExpectIntEq((label + ": starts at the left margin").c_str(), d.rows[0].x0,
                d.tc.text.margin.left);
}

// A note call and the sign after a name stay on the line they belong to.
void TestArabicNoteCallStaysOnItsLine() {
  DrawnHtml d;
  d.Run("", "<p>\xD8\xAF\xD8\xA7\xD8\xB1<sup><a href=\"#n\">1</a></sup> "
            "\xEF\xB7\xBA \xD9\x88\xD8\xB1\xD8\xAF</p>");
  const Text::RenderedGlyph *first = d.Find(0xFE8D), *call = d.Find('1'),
                            *sign = d.Find(0xFDFA), *last = d.Find(0xFEED);
  ExpectTrue("note call paragraph is drawn", first && call && sign && last);
  ExpectIntEq("the sign is on the line of the word before it", sign->y,
              first->y);
  ExpectIntEq("the word after it is on that line too", last->y, first->y);
  ExpectTrue("read from the right: word, call, sign, word",
             first->x > call->x && call->x > sign->x && sign->x > last->x);
  ExpectTrue("the call is raised, not on a line of its own",
             call->y < first->y && first->y - call->y < d.tc.text.GetHeight());
}

// In a book written from the right, one right-to-left letter anywhere in the
// paragraph is enough.
void TestDirectionInRightToLeftBook() {
  for (const char *language : {"he", "ar"}) {
    ExpectLine("Latin first", "<p>iPhone " H_AB "</p>", BA U" iPhone", true,
               "", language);
    ExpectLine("list item opening in Latin",
               "<ul><li>iPhone " H_AB "</li></ul>", BA U" iPhone \u2022", true,
               "", language);
    ExpectLine("letter after a style change",
               "<p>abc <b>de</b> <i>" H_AB "</i></p>", BA U" abc de", true, "",
               language);
    ExpectLine("no right-to-left letter", "<p>abc <b>de</b>.</p>", U"abc de.",
               false, "", language);
    ExpectLine("digits only", "<p>12.</p>", U".12", true, "", language);
  }
  ExpectLine("Latin first, English book", "<p>iPhone " H_AB "</p>",
             U"iPhone " BA, false, "", "en");

  // The letter that decides comes lines later.
  std::string body = "<p>";
  for (int i = 0; i < 30; i++)
    body += "word ";
  DrawnHtml d;
  d.language = "he";
  d.Run("", body + "<b>" H_AB "</b></p>");
  ExpectTrue("several rows", d.rows.size() > 3);
  const int right_edge =
      d.tc.text.LogicalWidthFor(true) - d.tc.text.margin.right;
  for (const DrawnHtml::Row &row : d.rows)
    ExpectIntEq("every row on the right", row.x1, right_edge);

  // A line break in the source is only a space.
  ExpectLine("first letter on the next source line",
             "<p>12\n" H_AB "</p>", BA U" 12", true, "", "en");
}

void TestParagraphDirection() {
  ExpectLine("bold inside Hebrew", "<p>" H_AB " <b>" H_GD "</b> " H_HV "</p>",
             VH U" " DG U" " BA, true);
  ExpectLine("Latin in italics inside Hebrew",
             "<p>" H_AB " <i>abc</i> " H_GD "</p>", DG U" abc " BA, true);
  ExpectLine("number first, punctuation last",
             "<p>12 <b>" H_AB "</b>, " H_GD ".</p>",
             U"." DG U" ," BA U" 12", true);
  ExpectLine("Latin and number last", "<p>" H_AB " <i>abc</i> 34.</p>",
             U".abc 34 " BA, true);
  ExpectLine("brackets", "<p>" H_AB " (<i>abc</i>) " H_GD "</p>",
             DG U" (abc) " BA, true);
  ExpectLine("Latin first stays left", "<p><a href=\"#x\">abc</a> " H_AB "</p>",
             U"abc " BA, false);
  ExpectLine("Hebrew words split by a tag in English",
             "<p>Qx <b>" H_AB "</b> " H_GD " z</p>", U"Qx " DG U" " BA U" z",
             false);
  ExpectLine("Arabic with a bold word and a number",
             "<p>\xD8\xAF\xD8\xA7\xD8\xB1 <b>\xD9\x88\xD8\xB1\xD8\xAF</b> "
             "12.</p>",
             U".12 \uFEA9\uFEAD\uFEED \uFEAD\uFE8D\uFEA9", true);
  ExpectLine("list item", "<ul><li>" H_AB " <b>" H_GD "</b></li></ul>",
             DG U" " BA U" \u2022", true);
  ExpectLine("numbers only, Hebrew book", "<p>12.</p>", U".12", true, "", "he");
  ExpectLine("numbers only, English book", "<p>12.</p>", U"12.", false, "",
             "en");

  // The mark that closes the paragraph does not hide its last line break.
  DrawnHtml broken, plain;
  broken.Run("", "<div>" H_AB "<br/></div><div>" H_GD "</div>");
  plain.Run("", "<div>ab<br/></div><div>cd</div>");
  ExpectTrue("two rows each",
             broken.tc.text.rendered_glyphs.size() > 2 &&
                 plain.tc.text.rendered_glyphs.size() > 2);
  ExpectIntEq("same gap between the two lines",
              broken.tc.text.rendered_glyphs.back().y,
              plain.tc.text.rendered_glyphs.back().y);

  // The paragraph after a right-to-left one starts on the left again.
  DrawnHtml after;
  after.Run("p { text-indent: 2em; }", "<p>" H_AB "</p><p>ab</p><p>cd</p>");
  ExpectTrue("three rows", after.rows.size() == 3);
  if (after.rows.size() == 3)
    ExpectIntEq("a later paragraph starts where the next one does",
                after.rows[1].x0, after.rows[2].x0);

  const std::string hebrew = "<p>" H_AB " <b>" H_GD "</b></p>";
  DrawnHtml centred;
  centred.Run("p { text-align: center; }", hebrew);
  ExpectTrue("one centred row", centred.rows.size() == 1);
  if (centred.rows.size() == 1) {
    const int left_space = centred.rows[0].x0 - centred.tc.text.margin.left;
    const int right_space = centred.tc.text.LogicalWidthFor(true) -
                            centred.tc.text.margin.right - centred.rows[0].x1;
    ExpectTrue("centred Hebrew",
               left_space - right_space <= 1 && right_space - left_space <= 1);
    ExpectTrue("centred Hebrew order", centred.rows[0].text == DG U" " BA);
  }
  ExpectLine("right aligned", hebrew, DG U" " BA, true,
             "p { text-align: right; }");

  // Over many lines, screens and pages: every line on its side, none lost.
  for (const char *align : {"", "p { text-align: justify; }"}) {
    std::string body = "<p>";
    const int words = 900;
    for (int i = 0; i < words; i++)
      body += i % 11 == 5 ? "<i>lat</i> " : i % 7 == 3 ? "<b>" H_GD "</b> "
                                                         : H_AB H_GD " ";
    DrawnHtml d;
    d.Run(align, body + "</p>");
    ExpectTrue("long paragraph spans pages", d.pages > 1);
    ExpectIntEq("long paragraph: no glyph over another", d.overlaps, 0);
    const int right_edge =
        d.tc.text.LogicalWidthFor(true) - d.tc.text.margin.right;
    int drawn = 0, off_side = 0, ragged = 0;
    for (size_t r = 0; r < d.rows.size(); r++) {
      const std::u32string &t = d.rows[r].text;
      drawn += 1 + (int)std::count(t.begin(), t.end(), U' ');
      // The second screen is narrower only in landscape; this is portrait.
      off_side += d.rows[r].x1 != right_edge;
      ragged += *align && r + 1 < d.rows.size() &&
                d.rows[r].x0 > d.tc.text.margin.left + 2;
    }
    ExpectIntEq("long paragraph draws every word", drawn, words);
    ExpectIntEq("long paragraph: every line ends at the right", off_side, 0);
    ExpectIntEq("justified lines reach the left margin", ragged, 0);
  }
}

// Long mixed paragraphs wrap inside the margins and lose no word.
void TestLongLtrParagraphWithRtlWordsWraps() {
  DrawnHtml d;
  std::string body = "<p>", expected;
  for (int i = 0; i < 300; i++) {
    char word[16];
    snprintf(word, sizeof(word), "w%03d", i);
    body += word;
    expected += word;
    body += i % 7 == 0 ? " \xD7\xA9\xD7\x9C " : " ";
  }
  d.Run("", body + "</p>");
  ExpectTrue("long mixed paragraph draws every word in order",
             d.tc.text.rendered_ascii == expected);
  ExpectIntEq("long mixed paragraph is not clipped", d.tc.text.clipped_glyphs, 0);
}

// More elements open than the parser keeps: the ones past the limit keep their
// text and add no style, and nothing they ask for stays on the ones below.
void TestElementsBeyondTheStackLimit() {
  const char *css = ".gone{display:none}"
      ".parent{font-size:150%;font-weight:bold;text-align:center;margin-left:20px}"
      ".child{font-size:60%;font-style:italic;text-align:right;margin-left:40px}";
  const std::string inside =
      "<div class=\"parent\"><p>A</p><div class=\"child\"><p class=\"child\">C</p>"
      "<small>D</small><big>J</big><b>E</b><i>K</i><u>L</u><sup>M</sup>"
      "<code>N</code><h2>F</h2><h5>O</h5><pre>P</pre><ul><li>Q</li></ul>"
      "<a href=\"#x\">G</a><table><tr><td>T</td></tr></table>"
      "<ruby>R<rt>U</rt></ruby><span class=\"gone\">H<b>H</b></span>"
      "<script>S</script><style>S</style></div><p>B</p></div>";
  // html, body and the parent are the other three elements.
  for (int wrappers = 0; wrappers <= 60; wrappers++) {
    DrawnHtml d;
    std::string body;
    for (int i = 0; i < wrappers; i++) body += "<div>";
    body += inside;
    for (int i = 0; i < wrappers; i++) body += "</div>";
    body += "<p>Z</p>";
    d.Run(css, body);
    const std::string label = "depth " + std::to_string(wrappers + 3) + " ";
    for (const char *c = "ACDJEKLMNFOPQGTRUBZ"; *c; c++)
      ExpectTrue((label + "keeps " + *c).c_str(), d.Find(*c) != nullptr);
    ExpectTrue((label + "hides H").c_str(), d.Find('H') == nullptr);
    ExpectTrue((label + "hides S").c_str(), d.Find('S') == nullptr);
    if (!d.Find('A') || !d.Find('B') || !d.Find('Z') || !d.Find('C')) continue;
    const Text::RenderedGlyph a = *d.Find('A'), b = *d.Find('B'),
                              c = *d.Find('C'), z = *d.Find('Z');
    ExpectIntEq((label + "after all: size").c_str(), z.width,
                d.tc.text.GetHeight() * 8 / 14);
    ExpectIntEq((label + "after all: style").c_str(), z.style, TEXT_STYLE_REGULAR);
    ExpectIntEq((label + "after all: left").c_str(), z.x, d.tc.text.margin.left);
    ExpectIntEq((label + "parent size kept").c_str(), b.width, a.width);
    ExpectIntEq((label + "parent style kept").c_str(), b.style, a.style);
    ExpectIntEq((label + "parent place kept").c_str(), b.x, a.x);
    const bool parent_fits = wrappers + 3 <= 32;
    ExpectTrue((label + "parent size").c_str(), (a.width > z.width) == parent_fits);
    ExpectTrue((label + "parent bold").c_str(),
               (a.style == TEXT_STYLE_BOLD) == parent_fits);
    if (wrappers + 4 > 32) {
      ExpectIntEq((label + "child adds no size").c_str(), c.width, a.width);
      ExpectIntEq((label + "child adds no style").c_str(), c.style, a.style);
      ExpectIntEq((label + "child adds no margin or alignment").c_str(), c.x,
                  a.x);
    } else {
      ExpectTrue((label + "child size").c_str(), c.width < a.width);
    }
  }
}

// Minified lists have no whitespace between items.
void TestMinifiedListItemsStartTheirOwnLine() {
  DrawnHtml d;
  d.Run("", "<ul><li>a</li><li>b</li></ul>");
  const Text::RenderedGlyph *a = d.Find('a'), *b = d.Find('b');
  ExpectTrue("minified list is drawn", a && b);
  ExpectTrue("second minified item starts its own line", b->y > a->y);
  ExpectIntEq("minified items line up", b->x, a->x);
  int bullets_on_b = 0;
  for (const Text::RenderedGlyph &g : d.tc.text.rendered_glyphs)
    bullets_on_b += g.codepoint == 0x2022 && g.y == b->y;
  ExpectIntEq("the marker sits beside its item", bullets_on_b, 1);

  DrawnHtml spaced;
  spaced.Run("", "<ul>\n<li>a</li>\n<li>b</li>\n</ul>");
  ExpectIntEq("whitespace between items does not change the layout",
              spaced.Find('b')->y, b->y);
}

// A rule on the last line of the first screen moves drawing to the second one;
// nothing after it may be lost or drawn on the wrong side.
void TestHrOnLastLineOfFirstScreen() {
  for (int size = 10; size <= 18; size += 2) {
    for (int before = 1; before < 32; before++) {
      DrawnHtml d;
      d.tc.text.SetPixelSize((u8)size);
      std::string body, expected;
      for (int i = 0; i < before + 60; i++) {
        char word[16];
        snprintf(word, sizeof(word), "w%03d", i);
        body += std::string("<p>") + word + "</p>";
        expected += word;
        if (i == before)
          body += "<hr/>";
      }
      d.Run("", body);
      ExpectTrue("rule near the screen edge loses no text",
                 d.tc.text.rendered_ascii == expected);
      ExpectIntEq("rule near the screen edge clips nothing",
                  d.tc.text.clipped_glyphs, 0);
    }
  }
}

// Elements nested deeper than the context stack must not unbalance it.
void TestDeepNestingKeepsOuterContext() {
  parsedata_t p{};
  parse_init(&p);
  parse_push(&p, TAG_BODY);
  parse_push(&p, TAG_P);
  for (int i = 0; i < 40; i++)
    parse_push(&p, TAG_DIV);
  for (int i = 0; i < 40; i++)
    parse_pop(&p);
  ExpectTrue("outer paragraph survives deep nesting", parse_in(&p, TAG_P));
  ExpectIntEq("only the outer elements remain", p.stacksize, 2);
}

// Tokens with arguments must never leak into text read from a page.
void TestPageTextReadersSkipTokenArguments() {
  TestCtx tc;
  Book book(tc.ctx);
  const u32 args[] = {
      'a', TEXT_LINK_START, 'X', 'b', TEXT_LINK_END, 'c',
      TEXT_IMAGE_PLAN, 'X', 'X', 'X', 'd', TEXT_HR_BOUNDS, 'X', 'X', 'e',
      TEXT_LINE_START_X, 'X', 'f', TEXT_COLOR, 'X', 'g', TEXT_BG_COLOR, 'X',
      TEXT_PARAGRAPH_CENTER, 'h', TEXT_PARAGRAPH_JUSTIFY, 'i', TEXT_SCREEN_BREAK,
      'j', TEXT_IMAGE_PLAN, 'X', 'X', 'X', TEXT_RTL_LINE_PX, 'X', 'k'};
  Page page(&book);
  page.SetBuffer(args, sizeof(args) / sizeof(args[0]));
  const std::vector<std::string> lines =
      page_text_extract_utils::ExtractTextLinesFromPage(&page);
  ExpectTrue("page lines contain only the text",
             lines.size() == 1 && lines[0] == "abcdefghijk");
  ExpectTrue("page preview contains only the text",
             page_text_extract_utils::ExtractPreviewText(&page, 100) ==
                 "abcdefghijk");

  // Letters whose low byte equals a heading marker are still letters.
  const u32 cyrillic[] = {0x410, 0x411, 'x'};
  Page russian(&book);
  russian.SetBuffer(cyrillic, 3);
  const std::vector<std::string> russian_lines =
      page_text_extract_utils::ExtractTextLinesFromPage(&russian);
  ExpectTrue("Cyrillic capitals are kept in page lines",
             russian_lines.size() == 1 &&
                 russian_lines[0] == "\xD0\x90\xD0\x91x");
}

int main() {
  TestPageTextReadersSkipTokenArguments();
  TestDeepNestingKeepsOuterContext();
  TestForcedJustifySurvivesPageBreak();
  TestLtrParagraphWithRtlWordStaysLeft();
  TestLongLtrParagraphWithRtlWordsWraps();
  TestArabicNoteCallStaysOnItsLine();
  TestParagraphDirection();
  TestDirectionInRightToLeftBook();
  TestMinifiedListItemsStartTheirOwnLine();
  TestElementsBeyondTheStackLimit();
  TestHrOnLastLineOfFirstScreen();
  TestNestedPublisherMarginsAreCapped();
  TestJustifiedLineWithLargeSlackReachesRightEdge();
  TestAlignedLinesMeasureEachLetterSize();
  TestCompleteJustifiedParagraphBalancesWordGaps();
  TestFootnoteReferenceMarkedAndExtracted();
  TestParagraphsNeverLeaveWidowsOrOrphans();
  TestFootnoteSuperscriptClassRestoresSize();
  TestScriptSpanWithFontSizeRestoresBaseSize();
  TestPublisherFontSizeDoesNotShrinkScriptsTwice();
  TestScriptTokensStayBalanced();
  TestJustifyMarkersAndSoftWraps();
  TestForcedModesKeepAuthorCenterAndRight();
  TestForcedJustifyHeadingsAndBr();
  TestClassedBoldAndDisplayBlockBr();
  TestClassTextDecoration();
  TestOppositeCssRules();
  TestPublisherColorTokens();
  TestPublisherColorKeepsSpacing();
  TestSpaceAfterInlineEndTagKept();
  TestPublisherColorSurvivesPageBreak();
  TestPublisherColorRendering();
  TestTableCellKeepsBreaksAndBold();
  TestEmbeddedCssParagraphSpacing();
  TestAdjacentDivsStartSeparateLines();
  TestAdjacentDivsAfterBandImageStartSeparateLines();
  TestEmbeddedCssAlignedLines();
  TestXmlAlignedLines();
  TestDisabledImageLayout();
  TestSearchHighlightGeometry();
  TestImageSelectionGeometry();
  TestSearchSurvivesPagination();
  TestXmlPageRenderingContinuity();
  TestParserOneRowOverfillClipsOnlyThatRow();
  TestScreenBreakDisagreementNeverDropsText();
  TestHrAtPageEdgeKeepsFollowingHeading();
  TestRubyAnnotationEmitsBrackets();
  TestRubyAnnotationRestoresBaseSize();
  TestTableDoesNotInheritSiblingFontSize();
  TestNestedTablePreservesOuterCells();
  TestMetadataCallbacksPreserveTitleAndStack();
  TestTableImgSuppressed();
  TestHiddenElementsDoNotEmitLayoutTokens();
  TestSemanticPageBreakVisibility();
  TestTightBlocksSuppressUserParagraphGap();
  TestUserParagraphSpacingAddsExtraBlankLines();
  TestUserParagraphSpacingSurvivesZeroPublisherMargin();
  TestBlockIndentSurvivesPageOverflow();
  TestFontSizeRestoreClearsSuppressOnlyFlag();
  TestFontSizeRestoreAdjustsPenYAfterBlockImageOverflow();
  TestSuppressOnlyDoesNotCrossBlockFontScopeStart();
  TestCssSpacingNearBottomAdvancesScreen();
  TestOverflowContinuationKeepsParagraphBoundary();
  TestTextOverflowMarksNextScreenAsDrawable();
  TestCssTopSpacingKeepsRenderableSlotsAtKnownPens();
  TestCssTopSpacingPreservesVisualParagraphGapNearBottom();
  TestCssTopOneLineSpacingNearBottomKeepsGapAndAdvances();
  TestUserParagraphSpacingNearBottomKeepsGapAndAdvances();
  TestInlineImageMarksScreenAsDrawableContent();
  TestStyledBandImageWithoutMarginTopDoesNotAddDefaultTopSpace();
  TestPostImageCssSpacingFlushesNearBottom();
  TestDecorativeBandImageSuppressesWrapperMargins();
  TestBandImageSeparatorSequenceMatchesRenderedHeight();
  TestBodyTextIndentIsInheritedAndClassZeroOverrides();
  TestImageOnlyParagraphKeepsExplicitBottomMargin();
  TestPublisherMarginsAreIndependent();
  TestHeadingsFollowPublisherSettings();
  TestNestedBlocksKeepTheirBottomMargin();
  TestPageBreakBeforeAlwaysUsesHardBreak();
  TestLargeFontPaginationDoesNotDropTextAcrossPages();
  printf("PASS: %d tests\n", g_pass);
  return 0;
}
