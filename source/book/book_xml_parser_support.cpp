// Support functions for book_xml_parser.cpp — adapter wrappers, inline-state
// helpers, text-flow utilities, and path normalisation. Previously lived in
// book_xml_parser.cpp's anonymous namespace.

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

bool AttrNameEquals(const char *name, const char *needle) {
  if (!name || !needle)
    return false;
  if (!strcmp(name, needle) || EqualsAsciiNoCase(name, needle))
    return true;
  const char *colon = strrchr(name, ':');
  return (colon && (strcmp(colon + 1, needle) == 0 ||
                    EqualsAsciiNoCase(colon + 1, needle)));
}

void AppendParagraphAlignMarker(parsedata_t *p,
                                book_xml_css_style_utils::TextAlign align) {
  if (!p)
    return;
  if (align == book_xml_css_style_utils::TextAlign::Center) {
    AppendParsedByte(p, TEXT_PARAGRAPH_CENTER);
  } else if (align == book_xml_css_style_utils::TextAlign::Right) {
    AppendParsedByte(p, TEXT_PARAGRAPH_RIGHT);
  } else if (align == book_xml_css_style_utils::TextAlign::Justify) {
    AppendParsedByte(p, TEXT_PARAGRAPH_JUSTIFY);
  } else {
    AppendParsedByte(p, TEXT_PARAGRAPH_LEFT);
  }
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
  const char *attr[3] = {"style", style, NULL};
  const epub_css_class_map::CssClassMargins css;
  // What came before already ended its line unless the pen is on one, so the
  // block boundary of <p> must not add another: a style or alignment token
  // after the last newline would make it do so.
  p->strip_leading_list_marker = !p->linebegan;
  bool early_return = false;
  book_xml_block_handler::HandleBlockElementStart(p, p->ts, "p", attr, css,
                                                  NULL, &early_return);
  p->strip_leading_list_marker = false;
  book_xml_element_style::ConfigureBlockTextAlign(p, "p", attr, css);
  if (p->stacksize > 0)
    p->elements[p->stacksize - 1].white_space =
        (u8)book_xml_css_style_utils::WhiteSpaceMode::Normal + 1;
  // A new page restores the alignment from this; the block stack has the one
  // in effect, after the reader's setting.
  p->last_p.style.clear();
  p->keep_punctuation_inside = true;
}

void KeepRtlPreformatted(parsedata_t *p, const char *text, size_t len) {
  if (!p || !text || p->stacksize == 0)
    return;
  const u8 pre = (u8)book_xml_css_style_utils::WhiteSpaceMode::PreWrap + 1;
  if (p->elements[p->stacksize - 1].white_space == pre)
    return;
  const unsigned char *s = reinterpret_cast<const unsigned char *>(text);
  for (size_t i = 0; i + 1 < len; ++i) {
    // UTF-8 of U+0590..U+08FF and U+FB1D..U+FEFF.
    if ((s[i] >= 0xD6 && s[i] <= 0xDF) ||
        (s[i] == 0xE0 && s[i + 1] >= 0xA0 && s[i + 1] <= 0xA3) ||
        (s[i] == 0xEF && s[i + 1] >= 0xAC && s[i + 1] <= 0xBB)) {
      FlushInlineTailAndDeferredStyle(p, p->ts);
      p->elements[p->stacksize - 1].white_space = pre;
      return;
    }
  }
}

bool AlignPreformatted(parsedata_t *p, const char *style) {
  using book_xml_css_style_utils::TextAlign;
  if (!p || !p->ts || !style || p->stacksize == 0)
    return false;
  const bool center = !strcmp(style, "text-align: center");
  if (!center && strcmp(style, "text-align: right"))
    return false;
  const TextAlign align = center ? TextAlign::Center : TextAlign::Right;
  FlushInlineTailAndDeferredStyle(p, p->ts);
  // Noted on the stack, so that a new page restores it.
  p->elements[p->stacksize - 1].has_block_text_align = true;
  p->elements[p->stacksize - 1].block_text_align = align;
  AppendParagraphAlignMarker(p, align);
  return true;
}

void EndPreformattedAlign(parsedata_t *p) {
  if (!p || !p->ts || p->stacksize == 0)
    return;
  FlushInlineTailAndDeferredStyle(p, p->ts);
  p->elements[p->stacksize - 1].has_block_text_align = false;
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
  // The paragraph spacing assumes the pen is on the last line: end an empty
  // one (after a break or a picture), or a small picture's.
  if (p->linebegan ? !has_words
                   : has_words && !book_xml_screen_advance::
                                      IsCurrentReadingScreenVisuallyEmpty(p))
    BreakFlowLine(p);
  p->paragraph_has_content = has_words;
  book_xml_block_handler::HandleBlockElementEnd(p, p->ts, "p");
  p->keep_punctuation_inside = false;
  const bool aligned = p->elements[p->stacksize - 1].has_block_text_align;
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

bool XmlNameEquals(const char *name, const char *needle) {
  if (!name || !needle)
    return false;
  if (!strcmp(name, needle) || EqualsAsciiNoCase(name, needle))
    return true;
  const char *colon = strrchr(name, ':');
  return (colon && (strcmp(colon + 1, needle) == 0 ||
                    EqualsAsciiNoCase(colon + 1, needle)));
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
  if (!p || p->stacksize == 0)
    return;
  p->elements[p->stacksize - 1].hidden = hidden;
}

} // namespace book_xml_parser_support
