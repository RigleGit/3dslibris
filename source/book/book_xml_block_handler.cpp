/*
    3dslibris - book_xml_block_handler.cpp

    Block element start/end handling.
    Extracted from book_xml_parser.cpp.
*/

#include "book/book_xml_block_handler.h"

#include "book/book.h"
#include "book/book_xml_block_utils.h"
#include "book/book_xml_css_resolver.h"
#include "book/book_xml_css_style_utils.h"
#include "book/book_xml_element_style.h"
#include "book/book_xml_flow_emission.h"
#include "book/book_xml_heading_handler.h"
#include "book/book_xml_inline_state.h"
#include "book/book_xml_list_utils.h"
#include "book/book_xml_parser_style_utils.h"
#include "book/book_xml_screen_advance.h"
#include "book/epub_css_class_map.h"
#include "book/page.h"
#include "book/page_buffer_utils.h"
#include "parse.h"
#include "shared/text_screen_geometry.h"
#include "shared/debug_log.h"
#include "shared/string_utils.h"
#include "shared/text_token_constants.h"
#include "ui/text.h"

#include <algorithm>
#include <string>

namespace {

using book_xml_block_handler::ApplyPublisherBlockMargins;
using book_xml_block_handler::ParsePublisherElementMarginTop;

// Applies the reader's text alignment mode to a body-text block: Left forces
// the book's justify to left, Justify turns left/unspecified into justify.
// Center and Right chosen by the book are kept in both modes.
static book_xml_css_style_utils::TextAlign ApplyTextAlignMode(
    const parsedata_t *p, book_xml_css_style_utils::TextAlign align) {
  using TA = book_xml_css_style_utils::TextAlign;
  const int mode = (p && p->book) ? p->book->GetTextAlignMode() : 0;
  if (mode == 1 && align == TA::Justify)
    return TA::Left;
  if (mode == 2 && align == TA::Left)
    return TA::Justify;
  return align;
}

static void AppendParagraphAlignMarker(
    parsedata_t *p, book_xml_css_style_utils::TextAlign align,
    bool allow_justify = true) {
  if (!p)
    return;
  if (!allow_justify && align == book_xml_css_style_utils::TextAlign::Justify)
    align = book_xml_css_style_utils::TextAlign::Left;
  if (align == book_xml_css_style_utils::TextAlign::Center)
    parse_append_page_byte(p, TEXT_PARAGRAPH_CENTER);
  else if (align == book_xml_css_style_utils::TextAlign::Right)
    parse_append_page_byte(p, TEXT_PARAGRAPH_RIGHT);
  else if (align == book_xml_css_style_utils::TextAlign::Justify)
    parse_append_page_byte(p, TEXT_PARAGRAPH_JUSTIFY);
  else
    parse_append_page_byte(p, TEXT_PARAGRAPH_LEFT);
}

static void RestoreActiveBlockTextAlignMarker(parsedata_t *p) {
  if (!p)
    return;
  const book_xml_css_style_utils::TextAlign *align =
      book_xml_inline_state::ActiveBlockTextAlign(p);
  AppendParagraphAlignMarker(
      p, align ? *align : book_xml_css_style_utils::TextAlign::Left);
}

static void AlignFreshLineToBlockMargin(parsedata_t *p, Text *ts) {
  if (!p || !ts)
    return;
  const int x = std::max(0, ts->margin.left + p->block_margin_left);
  if (p->pen.x == x)
    return;
  p->pen.x = x;
  if (!p->linebegan) {
    parse_append_page_byte(p, TEXT_LINE_START_X);
    parse_append_page_byte(p, (u32)x);
  }
}

static bool ParseInAnyEasyParagraphTightBlock(const parsedata_t *p) {
  if (!p)
    return false;
  for (u8 i = 0; i < p->stacksize; i++) {
    if (book_xml_block_utils::SuppressInnerParagraphSpacing(p->elements[i].tag))
      return true;
  }
  return false;
}

static bool IsBlockLevelElement(const char *el) {
  return !strcmp(el, "p") || !strcmp(el, "div") ||
         !strcmp(el, "h1") || !strcmp(el, "h2") || !strcmp(el, "h3") ||
         !strcmp(el, "h4") || !strcmp(el, "h5") || !strcmp(el, "h6") ||
         !strcmp(el, "section") || !strcmp(el, "article") ||
         !strcmp(el, "aside") || !strcmp(el, "blockquote") ||
         !strcmp(el, "header") || !strcmp(el, "footer") ||
         !strcmp(el, "figure") || !strcmp(el, "dl") ||
         !strcmp(el, "dt") || !strcmp(el, "dd");
}

// BLOCK_MARGIN_TRACE: per-block Margin[...] diagnostics. Off by default;
// fires twice (top + bottom) per block element on every page-emit call —
// dominant log volume on large EPUBs (~700k entries observed). Flip to 1
// only when debugging CSS margin resolution.
#ifndef BLOCK_MARGIN_TRACE
#define BLOCK_MARGIN_TRACE 0
#endif
static void LogResolvedBlockMargin(
    parsedata_t *p, const char *tag, const char *phase,
    const std::string &style_attr, const std::string &class_attr,
    const book_xml_css_style_utils::MarginTopResult &m,
    int line_h, int default_lf, int final_lf) {
#if defined(DSLIBRIS_DEBUG) && BLOCK_MARGIN_TRACE
  using Unit = book_xml_css_style_utils::MarginTopResult::Unit;
  const char *unit_str = (m.unit == Unit::None) ? "none" :
                         (m.unit == Unit::Px) ? "px" :
                         (m.unit == Unit::Percent) ? "%" :
                         (m.unit == Unit::Em) ? "em" : "?";
  DBG_LOGF(p->book->GetStatusReporter(),
    "Margin[%s/%s] cls=%s sty=%s unit=%s val=%d neg=%d lh=%d def=%d final=%d "
    "pbb=%d pbl=%d from_css=%d pen_y=%d lb=%d",
    tag, phase,
    class_attr.empty() ? "-" : class_attr.c_str(),
    style_attr.empty() ? "-" : style_attr.c_str(),
    unit_str, m.value, m.negative ? 1 : 0,
    line_h, default_lf, final_lf,
    p->pending.line_break ? 1 : 0,
    p->pending.blank_lines,
    p->pending.from_css ? 1 : 0,
    p->pen.y, p->linebegan ? 1 : 0);
#else
  (void)p; (void)tag; (void)phase; (void)style_attr;
  (void)class_attr; (void)m; (void)line_h; (void)default_lf; (void)final_lf;
#endif
}

static book_xml_css_style_utils::MarginTopResult
ParsePublisherElementMarginBottom(
    parsedata_t *p, const std::string &style, const std::string &klass,
    const epub_css_class_map::CssClassMap &css_class_map,
    const char *element_name) {
  if (!p || !p->book || !p->book->GetPublisherBlockMarginsEnabled())
    return book_xml_css_style_utils::MarginTopResult();
  return book_xml_css_resolver::ParseElementMarginBottomWithClass(
      style, klass, css_class_map, element_name);
}

// Keeps the bottom margin of the block just pushed with that element, so that a
// block opened inside it cannot replace it.
static void KeepBottomMargin(parsedata_t *p, const std::string &style,
                             const std::string &klass, const char *tag) {
  if (p->stack_overflow || p->stacksize == 0)
    return;
  ElementState &element = p->elements[p->stacksize - 1];
  element.margin_bottom = ParsePublisherElementMarginBottom(
      p, style, klass, p->css_class_map, tag);
  for (int i = 0; i + 1 < p->stacksize; i++) {
    if (p->elements[i].tag == element.tag)
      p->elements[i].holds_same_block = true;
  }
}

static book_xml_css_style_utils::MarginTopResult
KeptBottomMargin(const parsedata_t *p, context_t context) {
  using book_xml_css_style_utils::MarginTopResult;
  if (p->stack_overflow || p->stacksize == 0 ||
      p->elements[p->stacksize - 1].tag != context)
    return MarginTopResult();
  const ElementState &element = p->elements[p->stacksize - 1];
  const MarginTopResult &margin = element.margin_bottom;
  // Margins collapse: none on the outer block does not take away the space
  // that the block inside has just asked for.
  if (element.holds_same_block &&
      (margin.negative || margin.value == 0))
    return MarginTopResult();
  return margin;
}

static book_xml_css_style_utils::MarginTopResult ResolveBlockTextIndent(
    parsedata_t *p, const std::string &style, const std::string &klass,
    const epub_css_class_map::CssClassMargins &elem_css, bool include_tag) {
  using book_xml_css_style_utils::MarginTopResult;
  if (!p->book || !p->book->GetPublisherTextIndentEnabled())
    return MarginTopResult();
  MarginTopResult indent = book_xml_css_style_utils::ParseTextIndent(style.c_str());
  // Preserve the existing first-matching-class precedence for text-indent.
  if (indent.unit == MarginTopResult::Unit::None)
    indent = epub_css_class_map::LookupTextIndentForClassAttr(klass, p->css_class_map);
  if (indent.unit == MarginTopResult::Unit::None && include_tag)
    indent = elem_css.text_indent;
  return indent;
}

static FlowEmissionFns MakeLocalFlowEmissionFns() {
  FlowEmissionFns f;
  f.advance_screen = [](parsedata_t *p) {
    book_xml_screen_advance::AdvanceParsedScreen(p);
  };
  f.advance_page_overflow = [](parsedata_t *p, int lh) {
    book_xml_screen_advance::AdvanceParsedPageOnOverflow(p, lh);
  };
  f.flush_pending_block = [](parsedata_t *p, const char *tag) {
    book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(p, tag);
  };
  return f;
}

static void QueueTopMargin(parsedata_t *p, Text *ts, const char **attr,
                           const epub_css_class_map::CssClassMargins &elem_css,
                           const char *tag, const char *reason,
                           int default_lf) {
  const book_xml_css_style_utils::MarginTopResult mtr =
      ParsePublisherElementMarginTop(p, attr, elem_css);
  const int line_h = ts->GetHeight() + ts->linespacing;
  book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
      p, tag, reason, mtr, line_h, default_lf);
}

// aside, blockquote, caption and figure: a block with one blank line above.
static void StartSpacedBlock(
    parsedata_t *p, Text *ts, const char **attr,
    const epub_css_class_map::CssClassMargins &elem_css, context_t context,
    const char *tag, const char *reason) {
  parse_push(p, context);
  KeepBottomMargin(p, book_xml_css_resolver::ExtractStyleAttr(attr),
                   book_xml_css_resolver::ExtractClassAttr(attr), tag);
  ApplyPublisherBlockMargins(p, ts, attr, elem_css);
  QueueTopMargin(p, ts, attr, elem_css, tag, reason, 1);
}

// h4, h5 and h6. The larger headings live in book_xml_heading_handler.cpp.
static void StartMinorHeading(
    parsedata_t *p, Text *ts, const char **attr,
    const epub_css_class_map::CssClassMargins &elem_css, context_t context,
    int level, const char *tag) {
  parse_push(p, context);
  p->last_h.style = book_xml_css_resolver::ExtractStyleAttr(attr);
  p->last_h.klass = book_xml_css_resolver::ExtractClassAttr(attr);
  ApplyHeadingFontSize(p, ts, level, p->last_h.style, p->last_h.klass);
  AppendParagraphAlignMarker(
      p, book_xml_css_resolver::ResolveElementTextAlignWithClass(
             p->last_h.style, p->last_h.klass,
             book_xml_inline_state::ActiveBlockTextAlign(p), p->css_class_map, tag),
      false);
  parse_append_page_byte(p, TEXT_BOLD_ON);
  p->pos++;
  p->bold = true;
  const book_xml_css_style_utils::MarginTopResult mtr =
      ParsePublisherElementMarginTop(p, attr, elem_css);
  ApplyPublisherBlockMargins(p, ts, attr, elem_css);
  const int line_h = ts->GetHeight() + ts->linespacing;
  const int default_lf = !book_xml_screen_advance::Blankline(p) ? 2 : 0;
  const int lf_count = book_xml_parser_style_utils::ResolveBlockTopLinefeeds(
      default_lf, mtr, line_h,
      text_screen_geometry::ResolveReadingScreenGeometry(
          p->book ? p->book->GetOrientation() : 0, p->screen).width);
  LogResolvedBlockMargin(p, tag, "top", p->last_h.style,
                         p->last_h.klass, mtr, line_h, default_lf, lf_count);
  book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
      p, tag, "heading-top", mtr, line_h, default_lf);
  if (p->pending.blank_lines < 1)
    p->pending.blank_lines = 1;
}

static void StartRule(parsedata_t *p, Text *ts, const char **attr,
                      const epub_css_class_map::CssClassMargins &elem_css) {
  parse_push(p, TAG_UNKNOWN);
  p->last_hr.style = book_xml_css_resolver::ExtractStyleAttr(attr);
  p->last_hr.klass = book_xml_css_resolver::ExtractClassAttr(attr);
  const book_xml_css_style_utils::MarginTopResult mtr =
      ParsePublisherElementMarginTop(p, attr, elem_css);
  ApplyPublisherBlockMargins(p, ts, attr, elem_css);
  const int line_h = ts->GetHeight() + ts->linespacing;
  const int default_lf =
      !book_xml_screen_advance::Blankline(p) ? 1 : 0;
  const int lf_count = book_xml_parser_style_utils::ResolveBlockTopLinefeeds(
      default_lf, mtr, line_h,
        text_screen_geometry::ResolveReadingScreenGeometry(
            p->book ? p->book->GetOrientation() : 0, p->screen).width);
  LogResolvedBlockMargin(p, "hr", "top", p->last_hr.style,
                         p->last_hr.klass, mtr, line_h, default_lf, lf_count);
  book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
      p, "hr", "hr-top", mtr, line_h, default_lf);
  if (ShouldRenderHrRule(p->last_hr.style, p->last_hr.klass)) {
    book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(p, "hr");
    const int screen_width =
        p->book && orientation_utils::IsLandscape(p->book->GetOrientation())
            ? text_screen_geometry::ResolveReadingScreenGeometry(
                  p->book->GetOrientation(), p->screen).width
            : ts->display.width;
    const int content_left =
        ts->margin.left + parse_current_block_margin_left(p);
    const int content_right =
        screen_width - ts->margin.right -
        parse_current_block_margin_right(p);
    const int content_w = std::max(0, content_right - content_left);

    int rule_x0 = content_left;
    int rule_x1 = content_right;

    const book_xml_css_style_utils::MarginTopResult width_spec =
        book_xml_css_style_utils::ParseWidth(p->last_hr.style.c_str());
    if (width_spec.unit != book_xml_css_style_utils::MarginTopResult::Unit::None &&
        !width_spec.negative && content_w > 0) {
      const int css_w = book_xml_css_style_utils::ResolveHorizontalMarginPx(
          width_spec, content_w);
      const int rule_w = std::max(1, std::min(css_w, content_w));
      book_xml_css_style_utils::TextAlign align =
          book_xml_css_style_utils::TextAlign::Center;
      book_xml_css_style_utils::TextAlign from_style;
      if (book_xml_css_style_utils::TryParseTextAlign(
              p->last_hr.style.c_str(), &from_style)) {
        align = from_style;
      } else if (elem_css.has_text_align) {
        align = elem_css.text_align;
      }
      if (align == book_xml_css_style_utils::TextAlign::Left ||
          align == book_xml_css_style_utils::TextAlign::Justify) {
        rule_x0 = content_left;
        rule_x1 = content_left + rule_w;
      } else if (align == book_xml_css_style_utils::TextAlign::Right) {
        rule_x1 = content_right;
        rule_x0 = content_right - rule_w;
      } else {
        const int mid = (content_left + content_right) / 2;
        rule_x0 = mid - rule_w / 2;
        rule_x1 = rule_x0 + rule_w;
      }
      rule_x0 = std::max(content_left, std::min(content_right, rule_x0));
      rule_x1 = std::max(rule_x0, std::min(content_right, rule_x1));
    }

    const u32 x0_u = (u32)std::max(0, std::min(screen_width, rule_x0));
    const u32 x1_u = (u32)std::max(x0_u, (u32)std::min(screen_width, rule_x1));

    parse_append_page_byte(p, TEXT_HR_BOUNDS);
    parse_append_page_byte(p, x0_u);
    parse_append_page_byte(p, x1_u);
    p->current_screen_has_drawable_content = true;
    p->pen.y += ts->GetHeight() + ts->linespacing;
    p->pen.x = ts->margin.left;
    p->linebegan = false;
  }
}

// False: the item is hidden and nothing else of it is processed.
static bool StartListItem(parsedata_t *p, Text *ts, const char **attr) {
  parse_push(p, TAG_LI);
  book_xml_list_utils::MarkCurrentListItemPending(p, true);
  if (book_xml_inline_state::HasActiveStackHiddenStyle(p)) {
    return false;
  }
  const context_t active_list =
      book_xml_list_utils::GetActiveListContext(p);
  const int nested_indent =
      book_xml_list_utils::ResolveNestedListItemIndentPx(
          book_xml_list_utils::GetActiveListDepth(p), ts->GetAdvance(' '));
  if (nested_indent != 0) {
    parse_set_current_block_margins(
        p, parse_current_block_margin_left(p) + nested_indent,
        parse_current_block_margin_right(p));
  }
  const bool suppress_marker =
      book_xml_list_utils::HasSuppressedListMarkerContext(p) ||
      book_xml_list_utils::ParseListMarkerHiddenCssClass(p, attr);
  if (active_list == TAG_UL || active_list == TAG_OL) {
    // The previous item leaves its line break queued; emit it before the
    // marker, or the marker lands on that item's line.
    if (p->linebegan)
      book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(p, "li");
    if (p->linebegan && p->buflen > 0 && p->buf[p->buflen - 1] != '\n')
      book_xml_screen_advance::Linefeed(p);
    // Prevent orphan markers: if the marker's line is the last usable line
    // on the screen (chardata would immediately advance before the first
    // content character), push the marker to the next screen now.
    book_xml_screen_advance::AdvanceParsedPageOnOverflow(
        p, ts->GetHeight());
    AlignFreshLineToBlockMargin(p, ts);
    if (!suppress_marker) {
      if (active_list == TAG_UL) {
        parse_append_page_byte(p, 0x2022); // bullet '•'
        p->pen.x += ts->GetAdvance(0x2022) + ts->GetAdvance(' ');
      } else {
        const std::string marker = book_xml_list_utils::BuildOrderedListMarker(
            book_xml_list_utils::AdvanceOrderedListOrdinal(p),
            book_xml_list_utils::GetActiveOrderedListStyle(p));
        for (size_t i = 0; i < marker.size(); i++) {
          parse_append_page_byte(p, (u32)(unsigned char)marker[i]);
          p->pen.x += ts->GetAdvance((u32)(unsigned char)marker[i]);
        }
        p->pen.x += ts->GetAdvance(' ');
      }
      parse_append_page_byte(p, ' ');
      p->linebegan = true;
      p->strip_leading_list_marker = true;
    }
  }
  return true;
}

} // namespace

namespace book_xml_block_handler {

void ApplyPublisherBlockMargins(
    parsedata_t *p, Text *ts, const char **attr,
    const epub_css_class_map::CssClassMargins &elem_css) {
  if (!p || !p->book || !p->book->GetPublisherHorizontalMarginsEnabled())
    return;
  book_xml_element_style::ApplyElementBlockMargins(p, ts, attr, elem_css);
}

book_xml_css_style_utils::MarginTopResult ParsePublisherElementMarginTop(
    parsedata_t *p, const char **attr,
    const epub_css_class_map::CssClassMargins &elem_css) {
  if (!p || !p->book || !p->book->GetPublisherBlockMarginsEnabled())
    return book_xml_css_style_utils::MarginTopResult();
  return book_xml_element_style::ParseElementMarginTopWithClass(attr, elem_css);
}

bool HandleBlockElementStart(
    parsedata_t *p, Text *ts, const char *el, const char **attr,
    const epub_css_class_map::CssClassMargins &elem_css,
    const char *el_class_raw, bool *out_early_return) {
  if (!p || !ts || !el)
    return false;

  if (!strcmp(el, "html")) {
    parse_push(p, TAG_HTML);
  } else if (!strcmp(el, "aside")) {
    StartSpacedBlock(p, ts, attr, elem_css, TAG_ASIDE, "aside", "aside-top");
  } else if (!strcmp(el, "blockquote")) {
    StartSpacedBlock(p, ts, attr, elem_css, TAG_BLOCKQUOTE, "blockquote", "blockquote-top");
  } else if (!strcmp(el, "caption")) {
    StartSpacedBlock(p, ts, attr, elem_css, TAG_CAPTION, "caption", "caption-top");
  } else if (!strcmp(el, "dd")) {
    parse_push(p, TAG_DD);
    KeepBottomMargin(p, book_xml_css_resolver::ExtractStyleAttr(attr),
                     book_xml_css_resolver::ExtractClassAttr(attr), "dd");
    ApplyPublisherBlockMargins(p, ts, attr, elem_css);
    if (elem_css.margin_left.unit ==
        book_xml_css_style_utils::MarginTopResult::Unit::None) {
      const int space_advance = ts->GetAdvance(' ');
      const int legacy_dd_indent_px =
          space_advance > 0 ? 2 * space_advance : 12;
      parse_set_current_block_margins(
          p,
          parse_current_block_margin_left(p) + legacy_dd_indent_px,
          parse_current_block_margin_right(p));
    }
    QueueTopMargin(p, ts, attr, elem_css, "dd", "dd-top", 1);
  } else if (!strcmp(el, "body")) {
    parse_push(p, TAG_BODY);
    p->last_body.style = book_xml_css_resolver::ExtractStyleAttr(attr);
    p->last_body.klass = book_xml_css_resolver::ExtractClassAttr(attr);
    p->body_text_indent = ResolveBlockTextIndent(
        p, p->last_body.style, p->last_body.klass, elem_css, true);
  } else if (!strcmp(el, "div")) {
    // Image-only spacing suppression must not join later text divisions.
    if (!p->last_block_was_standalone_band_image || p->linebegan)
      book_xml_element_style::EnsureBlockBoundaryBeforeBlockStart(
          p, "div", "division-block-boundary");
    parse_push(p, TAG_DIV);
    const std::string style = book_xml_css_resolver::ExtractStyleAttr(attr);
    const std::string klass = book_xml_css_resolver::ExtractClassAttr(attr);
    KeepBottomMargin(p, style, klass, "div");
    p->div_text_indent =
        ResolveBlockTextIndent(p, style, klass, elem_css, false);
    ApplyPublisherBlockMargins(p, ts, attr, elem_css);
    QueueTopMargin(p, ts, attr, elem_css, "div", "div-top", 0);
  } else if (!strcmp(el, "dt")) {
    parse_push(p, TAG_DT);
    ApplyPublisherBlockMargins(p, ts, attr, elem_css);
  } else if (!strcmp(el, "figure")) {
    StartSpacedBlock(p, ts, attr, elem_css, TAG_FIGURE, "figure", "figure-top");
  } else if (!strcmp(el, "h4")) {
    StartMinorHeading(p, ts, attr, elem_css, TAG_H4, 4, "h4");
  } else if (!strcmp(el, "h5")) {
    StartMinorHeading(p, ts, attr, elem_css, TAG_H5, 5, "h5");
  } else if (!strcmp(el, "h6")) {
    StartMinorHeading(p, ts, attr, elem_css, TAG_H6, 6, "h6");
  } else if (!strcmp(el, "head")) {
    parse_push(p, TAG_HEAD);
  } else if (!strcmp(el, "ol")) {
    parse_push(p, TAG_OL);
    book_xml_list_utils::ConfigureElementListSemantics(p, attr);
  } else if (!strcmp(el, "p")) {
    const bool after_standalone_band_image =
        p->last_block_was_standalone_band_image;
    if (!p->strip_leading_list_marker && !after_standalone_band_image)
      book_xml_element_style::EnsureBlockBoundaryBeforeBlockStart(
          p, "p", "paragraph-block-boundary");
    parse_push(p, TAG_P);
    p->in_paragraph = true;
    p->paragraph_has_content = false;
    p->paragraph_has_standalone_band_image = false;
    p->paragraph_has_decorative_band_image = false;
    p->text_transform_word_start = true;
    p->last_p.style = book_xml_css_resolver::ExtractStyleAttr(attr);
    p->last_p.klass = book_xml_css_resolver::ExtractClassAttr(attr);
    p->paragraph_text_indent = ResolveBlockTextIndent(
        p, p->last_p.style, p->last_p.klass, elem_css, true);
    const book_xml_css_style_utils::TextAlign align =
        book_xml_css_resolver::ResolveElementTextAlignWithClass(
            p->last_p.style, p->last_p.klass,
            book_xml_inline_state::ActiveBlockTextAlign(p), p->css_class_map, "p");
    AppendParagraphAlignMarker(p, ApplyTextAlignMode(p, align));
    const bool tight_list_paragraph =
        book_xml_list_utils::HasPendingListItemContent(p);
    const bool tight_block_paragraph = ParseInAnyEasyParagraphTightBlock(p);
    const bool can_apply_top_margin =
        !tight_list_paragraph && !tight_block_paragraph;
    book_xml_css_style_utils::MarginTopResult mtr;
    mtr = ParsePublisherElementMarginTop(p, attr, elem_css);
    ApplyPublisherBlockMargins(p, ts, attr, elem_css);
    const int line_h = ts->GetHeight() + ts->linespacing;
    if (can_apply_top_margin && !after_standalone_band_image) {
      const int default_lf = 0;
      const int lf_count = book_xml_parser_style_utils::ResolveBlockTopLinefeeds(
          default_lf, mtr, line_h,
          text_screen_geometry::ResolveReadingScreenGeometry(
              p->book ? p->book->GetOrientation() : 0, p->screen).width);
      LogResolvedBlockMargin(p, "p", "top", p->last_p.style,
                             p->last_p.klass, mtr, line_h, default_lf, lf_count);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "p", "paragraph-top", mtr, line_h, default_lf);
#if defined(DSLIBRIS_DEBUG) && BLOCK_MARGIN_TRACE
      DBG_LOGF(p->book->GetStatusReporter(),
        "P-START cls=%s pbb=%d pbl=%d from_css=%d pen_y=%d lb=%d scr=%d buflen=%d",
        p->last_p.klass.empty() ? "-" : p->last_p.klass.c_str(),
        p->pending.line_break ? 1 : 0,
        p->pending.blank_lines,
        p->pending.from_css ? 1 : 0,
        p->pen.y, p->linebegan ? 1 : 0, p->screen, p->buflen);
#endif
    } else {
      const char *phase = "top-skipped";
      if (tight_list_paragraph)
        phase = "top-skipped-tight-list";
      else if (tight_block_paragraph)
        phase = "top-skipped-tight-block";
      else if (after_standalone_band_image)
        phase = "top-skipped-after-band-image";
      LogResolvedBlockMargin(p, "p", phase, p->last_p.style, p->last_p.klass,
                             mtr, line_h, 0, 0);
    }
    p->last_block_was_standalone_band_image = false;
  } else if (!strcmp(el, "hr")) {
    StartRule(p, ts, attr, elem_css);
  } else if (!strcmp(el, "pre")) {
    parse_push(p, TAG_PRE);
    p->preformatted_wrap_enabled = true;
    parse_append_page_byte(p, TEXT_PRE_ON);
    if (!p->mono) {
      parse_append_page_byte(p, TEXT_MONO_ON);
      p->mono = true;
      ts->SetStyle(book_xml_parser_style_utils::ResolveParsedTextStyle(
          p->bold, p->italic, p->mono));
    }
  } else if (!strcmp(el, "li")) {
    if (!StartListItem(p, ts, attr)) {
      if (out_early_return)
        *out_early_return = true;
      return true;
    }
  } else if (!strcmp(el, "script")) {
    parse_push(p, TAG_SCRIPT);
  } else if (!strcmp(el, "style")) {
    parse_push(p, TAG_STYLE);
  } else if (!strcmp(el, "ul")) {
    parse_push(p, TAG_UL);
    book_xml_list_utils::ConfigureElementListSemantics(p, attr);
  } else {
    return false;
  }

  return true;
}

bool HandleBlockElementEnd(parsedata_t *p, Text *ts, const char *el) {
  if (!p || !ts || !el)
    return false;

  const FlowEmissionFns fns = MakeLocalFlowEmissionFns();
  if (!strcmp(el, "br")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    book_xml_screen_advance::FlushPendingBlockSpacingBeforeContent(p, "br");
    book_xml_screen_advance::Linefeed(p);
  } else if (!strcmp(el, "aside")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          KeptBottomMargin(p, TAG_ASIDE);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "aside", "aside-bottom", mbr, line_h, 2);
    }
    p->block_margin_left = 0;
    p->block_margin_right = 0;
  } else if (!strcmp(el, "blockquote")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          KeptBottomMargin(p, TAG_BLOCKQUOTE);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "blockquote", "blockquote-bottom", mbr, line_h, 1);
    }
    p->block_margin_left = 0;
    p->block_margin_right = 0;
  } else if (!strcmp(el, "caption")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          KeptBottomMargin(p, TAG_CAPTION);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "caption", "caption-bottom", mbr, line_h, 1);
    }
    p->block_margin_left = 0;
    p->block_margin_right = 0;
  } else if (!strcmp(el, "dd")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          KeptBottomMargin(p, TAG_DD);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "dd", "dd-bottom", mbr, line_h, 1);
    }
    p->block_margin_left = 0;
    p->block_margin_right = 0;
  } else if (!strcmp(el, "figure")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          KeptBottomMargin(p, TAG_FIGURE);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "figure", "figure-bottom", mbr, line_h, 1);
    }
    p->block_margin_left = 0;
    p->block_margin_right = 0;
  } else if (!strcmp(el, "p")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    if (p->paragraph_has_content &&
        !book_xml_list_utils::IsInsideListItem(p) &&
        !ParseInAnyEasyParagraphTightBlock(p)) {
      const int line_h = ts->GetHeight() + ts->linespacing;
      book_xml_css_style_utils::MarginTopResult mbr;
      if (p->book->GetPublisherBlockMarginsEnabled()) {
        mbr = ParsePublisherElementMarginBottom(
              p, p->last_p.style, p->last_p.klass, p->css_class_map, "p");
      }
      const int default_lf = 1 + p->book->GetParagraphSpacing();
      const int lf_count = book_xml_parser_style_utils::ResolveBlockBottomLinefeeds(
          default_lf, mbr, line_h,
          text_screen_geometry::ResolveReadingScreenGeometry(
              p->book ? p->book->GetOrientation() : 0, p->screen).width);
      LogResolvedBlockMargin(p, "p", "bottom", p->last_p.style,
                             p->last_p.klass, mbr, line_h, default_lf, lf_count);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "p", "paragraph-bottom", mbr, line_h, default_lf);
      if (p->book->GetParagraphSpacing() > 0) {
        book_xml_screen_advance::QueueBlockSpacingLines(
            p, 1 + p->book->GetParagraphSpacing(), "p",
            "paragraph-user-spacing", false);
      }
      if (!p->pending.from_css && p->pending.blank_lines < 1)
        p->pending.blank_lines = 1;
#if defined(DSLIBRIS_DEBUG) && BLOCK_MARGIN_TRACE
      DBG_LOGF(p->book->GetStatusReporter(),
        "P-END cls=%s pbb=%d pbl=%d from_css=%d pen_y=%d lb=%d scr=%d",
        p->last_p.klass.empty() ? "-" : p->last_p.klass.c_str(),
        p->pending.line_break ? 1 : 0,
        p->pending.blank_lines,
        p->pending.from_css ? 1 : 0,
        p->pen.y, p->linebegan ? 1 : 0, p->screen);
#endif
    }
    if (!p->paragraph_has_content && p->paragraph_has_standalone_band_image &&
        !p->paragraph_has_decorative_band_image &&
        p->book->GetPublisherBlockMarginsEnabled()) {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          ParsePublisherElementMarginBottom(
              p, p->last_p.style, p->last_p.klass, p->css_class_map, "p");
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "p", "image-paragraph-bottom", mbr, line_h, 0);
    }
    RestoreActiveBlockTextAlignMarker(p);
    p->last_block_was_standalone_band_image =
        !p->paragraph_has_content && p->paragraph_has_standalone_band_image;
    p->in_paragraph = false;
    p->paragraph_has_content = false;
    p->paragraph_has_standalone_band_image = false;
    p->paragraph_has_decorative_band_image = false;
    p->block_margin_left = 0;
    p->block_margin_right = 0;
  } else if (!strcmp(el, "div")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          KeptBottomMargin(p, TAG_DIV);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "div", "div-bottom", mbr, line_h, 0);
    }
    p->block_margin_left = 0;
    p->block_margin_right = 0;
    p->div_text_indent = book_xml_css_style_utils::MarginTopResult();
  } else if (!strcmp(el, "h1")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          ParsePublisherElementMarginBottom(
              p, p->last_h1.style, p->last_h1.klass, p->css_class_map, "h1");
      const int default_lf = 2;
      const int lf_count = book_xml_parser_style_utils::ResolveBlockBottomLinefeeds(
          default_lf, mbr, line_h,
          text_screen_geometry::ResolveReadingScreenGeometry(
              p->book ? p->book->GetOrientation() : 0, p->screen).width);
      LogResolvedBlockMargin(p, "h1", "bottom", p->last_h1.style,
                             p->last_h1.klass, mbr, line_h, default_lf, lf_count);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "h1", "heading-bottom", mbr, line_h, default_lf);
    }
    RestoreHeadingFontSize(p, ts);
    RestoreActiveBlockTextAlignMarker(p);
    if (!Trim(p->doc_heading).empty())
      p->doc_heading_complete = true;
    p->block_margin_left = 0;
    p->block_margin_right = 0;
  } else if (!strcmp(el, "h2")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          ParsePublisherElementMarginBottom(
              p, p->last_h2.style, p->last_h2.klass, p->css_class_map, "h2");
      const int default_lf = 1;
      const int lf_count = book_xml_parser_style_utils::ResolveBlockBottomLinefeeds(
          default_lf, mbr, line_h,
          text_screen_geometry::ResolveReadingScreenGeometry(
              p->book ? p->book->GetOrientation() : 0, p->screen).width);
      LogResolvedBlockMargin(p, "h2", "bottom", p->last_h2.style,
                             p->last_h2.klass, mbr, line_h, default_lf, lf_count);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, "h2", "heading-bottom", mbr, line_h, default_lf);
    }
    RestoreHeadingFontSize(p, ts);
    RestoreActiveBlockTextAlignMarker(p);
    if (!Trim(p->doc_heading).empty())
      p->doc_heading_complete = true;
    p->block_margin_left = 0;
    p->block_margin_right = 0;
  } else if (!strcmp(el, "h3") || !strcmp(el, "h4") || !strcmp(el, "h5") ||
             !strcmp(el, "h6") || !strcmp(el, "hr")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    if (!strcmp(el, "hr")) {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          ParsePublisherElementMarginBottom(
              p, p->last_hr.style, p->last_hr.klass, p->css_class_map, "hr");
      const int default_lf = 2;
      const int lf_count = book_xml_parser_style_utils::ResolveBlockBottomLinefeeds(
          default_lf, mbr, line_h,
          text_screen_geometry::ResolveReadingScreenGeometry(
              p->book ? p->book->GetOrientation() : 0, p->screen).width);
      LogResolvedBlockMargin(p, "hr", "bottom", p->last_hr.style,
                             p->last_hr.klass, mbr, line_h, default_lf, lf_count);
      if (ShouldRenderHrRule(p->last_hr.style, p->last_hr.klass)) {
        // TEXT_HR_BOUNDS was emitted, so the renderer has linebegan=false.
        // Emit \n bytes for overflow check only — do NOT advance pen.y.
        for (int i = 0; i < lf_count; i++)
          parse_append_page_byte(p, '\n');
      } else {
        for (int i = 0; i < lf_count; i++)
          book_xml_screen_advance::Linefeed(p);
      }
    } else {
      const int line_h = ts->GetHeight() + ts->linespacing;
      const book_xml_css_style_utils::MarginTopResult mbr =
          ParsePublisherElementMarginBottom(
              p, p->last_h.style, p->last_h.klass, p->css_class_map, el);
      const int default_lf = 2;
      const int lf_count = book_xml_parser_style_utils::ResolveBlockBottomLinefeeds(
          default_lf, mbr, line_h,
          text_screen_geometry::ResolveReadingScreenGeometry(
              p->book ? p->book->GetOrientation() : 0, p->screen).width);
      LogResolvedBlockMargin(p, el, "bottom", p->last_h.style,
                             p->last_h.klass, mbr, line_h, default_lf, lf_count);
      book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
          p, el, "heading-bottom", mbr, line_h, default_lf);
      RestoreHeadingFontSize(p, ts);
    }
    if (strcmp(el, "hr"))
      RestoreActiveBlockTextAlignMarker(p);
    if (!strcmp(el, "h3") && !Trim(p->doc_heading).empty())
      p->doc_heading_complete = true;
    p->block_margin_left = 0;
    p->block_margin_right = 0;
  } else if (!strcmp(el, "pre")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    parse_append_page_byte(p, TEXT_PRE_OFF);
    p->preformatted_wrap_enabled = false;
    book_xml_screen_advance::QueueBlockSpacingLines(
        p, 2, "pre", "block-bottom", false);
  } else if (!strcmp(el, "code") || !strcmp(el, "tt") ||
             !strcmp(el, "kbd") || !strcmp(el, "samp")) {
    // no-op: inline code elements have no end-side block action
  } else if (!strcmp(el, "li") || !strcmp(el, "ul") || !strcmp(el, "ol")) {
    book_xml_flow_emission::FlushInlineTailAndDeferredStyle(p, ts, fns);
    if (!strcmp(el, "li"))
      p->strip_leading_list_marker = false;
    if (p->linebegan)
      book_xml_screen_advance::QueueBlockSpacingLines(
          p, 1, el, "list-item-bottom", false);
  } else {
    return false;
  }

  return true;
}

void ApplyDisplayBlockPromotion(
    parsedata_t *p, Text *ts, const char *el, const char **attr,
    const epub_css_class_map::CssClassMargins &elem_css) {
  if (!p || !ts || !el)
    return;
  if (IsBlockLevelElement(el))
    return;
  // <br> is a single forced linefeed (emitted by its end handler); promoting
  // it to a block would add a second one when the author sets display:block.
  if (!strcmp(el, "br"))
    return;
  if (p->in_paragraph)
    return;
  if (!elem_css.is_display_block)
    return;
  if (!book_xml_screen_advance::Blankline(p))
    book_xml_screen_advance::Linefeed(p);
  const book_xml_css_style_utils::MarginTopResult mtr =
      ParsePublisherElementMarginTop(p, attr, elem_css);
  ApplyPublisherBlockMargins(p, ts, attr, elem_css);
  const int line_h = ts->GetHeight() + ts->linespacing;
  const int default_lf = 1;
  book_xml_screen_advance::QueueBlockSpacingFromMarginResult(
      p, el, "block-top", mtr, line_h, default_lf);
}

} // namespace book_xml_block_handler
