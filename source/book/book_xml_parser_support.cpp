// Support functions for book_xml_parser.cpp — adapter wrappers, inline-state
// helpers, text-flow utilities, and path normalisation. Previously lived in
// book_xml_parser.cpp's anonymous namespace.

#include "book/paragraph_direction.h"
#include "book/book_xml_parser_support.h"

#include "book/book_xml_block_handler.h"
#include "book/book_xml_block_utils.h"
#include "book/book_xml_inline_state.h"
#include "book/book_xml_css_style_utils.h"
#include "book/book_xml_element_style.h"
#include "book/book_xml_hidden_utils.h"
#include "book/epub_css_class_map.h"
#include "book/book_xml_parser_style_utils.h"
#include "book/book_xml_flow_emission.h"
#include "book/book_xml_screen_advance.h"
#include "book/book_xml_text_emit.h"
#include "shared/string_utils.h"
#include "shared/text_unicode_utils.h"
#include "ui/text.h"
#include "parse.h"

#include <algorithm>
#include <string>
#include <vector>

namespace book_xml_parser_support {

void AppendParsedByte(parsedata_t *p, u32 c) {
  parse_append_page_byte(p, c);
}

bool HasVisibleTextContentUtf8(const char *txt, int txtlen) {
  if (!txt || txtlen <= 0)
    return false;
  size_t offset = 0;
  while (offset < (size_t)txtlen) {
    uint32_t cp = 0;
    const size_t consumed = text_unicode_utils::DecodeNextDisplayCodepoint(
        txt + offset, (size_t)txtlen - offset, &cp);
    if (consumed == 0) {
      offset++;
      continue;
    }
    if (!iswhitespace((u32)cp))
      return true;
    offset += consumed;
  }
  return false;
}

void QueueDeferredStyleSync(parsedata_t *p, bool want_bold, bool want_italic,
                            bool want_underline, u8 want_underline_style,
                            bool want_overline, bool want_strikethrough,
                            bool want_superscript, bool want_subscript,
                            bool want_mono) {
  book_xml_inline_state::QueueDeferredStyleSync(
      p, want_bold, want_italic, want_underline, want_underline_style,
      want_overline, want_strikethrough, want_superscript, want_subscript,
      want_mono);
}

bool ClassListContains(const char *class_attr, const char *needle) {
  if (!class_attr || !needle || !needle[0])
    return false;

  const std::string classes = ToLowerAscii(std::string(class_attr));
  const std::string target = ToLowerAscii(std::string(needle));
  size_t pos = 0;
  while (pos < classes.size()) {
    while (pos < classes.size() &&
           (classes[pos] == ' ' || classes[pos] == '\t' ||
            classes[pos] == '\r' || classes[pos] == '\n'))
      pos++;
    const size_t start = pos;
    while (pos < classes.size() &&
           classes[pos] != ' ' && classes[pos] != '\t' &&
           classes[pos] != '\r' && classes[pos] != '\n')
      pos++;
    if (pos > start && classes.substr(start, pos - start) == target)
      return true;
  }
  return false;
}

void AppendParagraphAlignMarker(parsedata_t *p,
                                book_xml_css_style_utils::TextAlign align) {
  if (!p)
    return;
  AppendParsedByte(p, book_xml_css_style_utils::ParagraphAlignToken(align));
}

void RestoreActiveBlockTextAlignMarker(parsedata_t *p) {
  if (!p)
    return;
  const book_xml_css_style_utils::TextAlign *align =
      book_xml_inline_state::ActiveBlockTextAlign(p);
  AppendParagraphAlignMarker(
      p, align ? *align : book_xml_css_style_utils::TextAlign::Left);
}

void OpenFlowParagraph(parsedata_t *p, const char *style) {
  if (!p || !p->ts || !style)
    return;
  paragraph_direction::End(p);
  const char *attr[3] = {"style", style, NULL};
  const epub_css_class_map::CssClassMargins css;
  // What came before already ended its line unless the pen is on one, so the
  // block boundary of <p> must not add another: a style or alignment token
  // after the last newline would make it do so.
  p->strip_source_list_marker = false;
  p->previous_line_ended = !p->linebegan;
  bool early_return = false;
  book_xml_block_handler::HandleBlockElementStart(p, p->ts, "p", attr, css,
                                                  NULL, &early_return);
  p->previous_line_ended = false;
  book_xml_element_style::ConfigureBlockTextAlign(p, "p", attr, css);
  if (ElementState *element = parse_current_element(p))
    element->white_space =
        (u8)book_xml_css_style_utils::WhiteSpaceMode::Normal + 1;
  // A new page restores the alignment from this; the block stack has the one
  // in effect, after the reader's setting.
  p->last_p.style.clear();
  p->keep_punctuation_inside = true;
}

bool AlignPreformatted(parsedata_t *p, const char *style) {
  using book_xml_css_style_utils::TextAlign;
  ElementState *element = parse_current_element(p);
  if (!element || !p->ts || !style)
    return false;
  const bool center = !strcmp(style, "text-align: center");
  if (!center && strcmp(style, "text-align: right"))
    return false;
  const TextAlign align = center ? TextAlign::Center : TextAlign::Right;
  FlushInlineTailAndDeferredStyle(p, p->ts);
  // Noted on the stack, so that a new page restores it.
  element->has_block_text_align = true;
  element->block_text_align = align;
  AppendParagraphAlignMarker(p, align);
  return true;
}

void EndPreformattedAlign(parsedata_t *p) {
  ElementState *element = parse_current_element(p);
  if (!element || !p->ts)
    return;
  FlushInlineTailAndDeferredStyle(p, p->ts);
  element->has_block_text_align = false;
  RestoreActiveBlockTextAlignMarker(p);
}

void BreakFlowLine(parsedata_t *p) {
  if (!p || !p->ts)
    return;
  FlushInlineTailAndDeferredStyle(p, p->ts);
  book_xml_screen_advance::Linefeed(p);
  book_xml_screen_advance::AdvanceParsedPageOnOverflow(p, p->ts->GetHeight());
}

void CloseFlowParagraph(parsedata_t *p, bool has_words) {
  if (!p || !p->ts || p->stacksize == 0)
    return;
  FlushInlineTailBeforeElementEnd(p, p->ts, "p");
  FlushInlineTailAndDeferredStyle(p, p->ts);
  paragraph_direction::End(p);
  // The paragraph spacing assumes the pen is on the last line: end an empty
  // one (after a break or a picture), or a small picture's.
  if (p->linebegan ? !has_words
                   : has_words && !book_xml_screen_advance::
                                      IsCurrentReadingScreenVisuallyEmpty(p))
    BreakFlowLine(p);
  p->paragraph_has_content = has_words;
  book_xml_block_handler::HandleBlockElementEnd(p, p->ts, "p");
  p->keep_punctuation_inside = false;
  const ElementState *element = parse_current_element(p);
  const bool aligned = element && element->has_block_text_align;
  parse_pop(p);
  if (aligned)
    RestoreActiveBlockTextAlignMarker(p);
}

bool HasActiveStackHiddenStyle(const parsedata_t *p) {
  return book_xml_inline_state::HasActiveStackHiddenStyle(p);
}

void linefeed(parsedata_t *p) { book_xml_screen_advance::Linefeed(p); }
bool blankline(parsedata_t *p) { return book_xml_screen_advance::Blankline(p); }
void ApplyClearBreak(parsedata_t *p) { book_xml_screen_advance::ApplyClearBreak(p); }
void RestoreParsedInlineLinkMarker(parsedata_t *p) {
  book_xml_inline_state::RestoreParsedInlineLinkMarker(p);
}
bool IsCurrentReadingScreenVisuallyEmpty(const parsedata_t *p) {
  return book_xml_screen_advance::IsCurrentReadingScreenVisuallyEmpty(p);
}
void AdvanceParsedPageOnOverflow(parsedata_t *p, int lh) {
  book_xml_screen_advance::AdvanceParsedPageOnOverflow(p, lh);
}
void AdvanceParsedScreen(parsedata_t *p) {
  book_xml_screen_advance::AdvanceParsedScreen(p);
}
void ForcePageBreak(parsedata_t *p) {
  book_xml_screen_advance::ForcePageBreak(p);
}
void ForceHardPageBreak(parsedata_t *p) {
  book_xml_screen_advance::ForceHardPageBreak(p);
}
void QueueBlockSpacingLines(parsedata_t *p, int lines, const char *tag,
                            const char *reason, bool from_css) {
  book_xml_screen_advance::QueueBlockSpacingLines(p, lines, tag, reason, from_css);
}
void QueueBlockSpacingFromMarginResult(
    parsedata_t *p, const char *tag, const char *reason,
    const book_xml_css_style_utils::MarginTopResult &mtr,
    int line_h, int default_lf) {
  book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
      p, tag, reason, mtr, line_h, default_lf);
}
void FlushPendingBlockSpacingBeforeContent(parsedata_t *p, const char *tag) {
  book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(p, tag);
}

static void FlowAdvanceScreen(parsedata_t *p) {
  book_xml_screen_advance::AdvanceParsedScreen(p);
}
static void FlowAdvancePageOverflow(parsedata_t *p, int lh) {
  book_xml_screen_advance::AdvanceParsedPageOnOverflow(p, lh);
}
static void FlowFlushPendingBlock(parsedata_t *p, const char *tag) {
  book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(p, tag);
}

FlowEmissionFns MakeFlowEmissionFns() {
  FlowEmissionFns f;
  f.advance_screen = FlowAdvanceScreen;
  f.advance_page_overflow = FlowAdvancePageOverflow;
  f.flush_pending_block = FlowFlushPendingBlock;
  return f;
}

void ApplyDeferredStyleSync(parsedata_t *p, Text *ts) {
  book_xml_flow_emission::ApplyDeferredStyleSync(p, ts);
}
void FlushInlineTailAndDeferredStyle(parsedata_t *p, Text *ts) {
  book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, MakeFlowEmissionFns());
}
void QueueFlowedFragmentRaw(parsedata_t *p, const XML_Char *txt, int txtlen) {
  book_xml_flow_emission::QueueFlowedFragmentRaw(p, txt, txtlen, MakeFlowEmissionFns());
}

bool IsBlockLevelElement(const char *el) {
  return !strcmp(el, "p") || !strcmp(el, "div") ||
         !strcmp(el, "h1") || !strcmp(el, "h2") || !strcmp(el, "h3") ||
         !strcmp(el, "h4") || !strcmp(el, "h5") || !strcmp(el, "h6") ||
         !strcmp(el, "section") || !strcmp(el, "article") ||
         !strcmp(el, "aside") || !strcmp(el, "blockquote") ||
         !strcmp(el, "header") || !strcmp(el, "footer") ||
         !strcmp(el, "figure") || !strcmp(el, "dl") ||
         !strcmp(el, "dt") || !strcmp(el, "dd");
}

bool EndsTextParagraph(const char *el) {
  static const char *const kOther[] = {"li", "ul", "ol", "table", "tr",
                                       "td", "th", "pre", "caption",
                                       "figcaption", "body", "title",
                                       "subtitle", "v", "text-author"};
  if (IsBlockLevelElement(el))
    return true;
  for (size_t i = 0; i < sizeof(kOther) / sizeof(kOther[0]); ++i)
    if (!strcmp(el, kOther[i]))
      return true;
  return false;
}

bool BehavesAsBlock(const char *el,
                    const epub_css_class_map::CssClassMargins &elem_css) {
  return IsBlockLevelElement(el) || elem_css.is_display_block;
}

bool IsFigureContainerElement(const char *el, const char *class_attr) {
  if (!el)
    return false;
  if (!strcmp(el, "figure"))
    return true;
  return !strcmp(el, "div") && ClassListContains(class_attr, "figure");
}

void FlushInlineTailBeforeElementStart(parsedata_t *p, Text *ts,
                                       const char *el) {
  if (!p)
    return;

  if (el && IsBlockLevelElement(el) && !p->inline_text_tail.empty() &&
      !HasVisibleTextContentUtf8(p->inline_text_tail.c_str(),
                                 (int)p->inline_text_tail.size())) {
    p->inline_text_tail.clear();
    ApplyDeferredStyleSync(p, ts);
    return;
  }

  FlushInlineTailAndDeferredStyle(p, ts);
}

void FlushInlineTailBeforeElementEnd(parsedata_t *p, Text *ts, const char *el) {
  if (!p)
    return;

  if (el && IsBlockLevelElement(el) && !p->inline_text_tail.empty() &&
      !HasVisibleTextContentUtf8(p->inline_text_tail.c_str(),
                                 (int)p->inline_text_tail.size())) {
    p->inline_text_tail.clear();
    ApplyDeferredStyleSync(p, ts);
    return;
  }

  // A paragraph end flushes the whole (coalesced) paragraph text at once, which
  // lets the emitter plan its line count (widow/orphan control).
  p->paragraph_text_complete = el && !strcmp(el, "p");
  FlushInlineTailAndDeferredStyle(p, ts);
  p->paragraph_text_complete = false;
}

void SetCurrentStackHidden(parsedata_t *p, bool hidden) {
  if (!p)
    return;
  // Hiding is not a style: it holds past the end of the stack too.
  if (p->stack_overflow) {
    if (hidden && !p->overflow_hidden)
      p->overflow_hidden = p->stack_overflow;
  } else if (ElementState *element = parse_current_element(p)) {
    element->hidden = hidden;
  }
}

} // namespace book_xml_parser_support
