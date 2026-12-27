/*
    3dslibris - book_xml_inline_handler.cpp

    Inline element start/end handling and CSS-based inline styling.
    Extracted from book_xml_parser.cpp.
*/

#include "book/book_xml_inline_handler.h"

#include "book/book.h"
#include "book/book_xml_css_resolver.h"
#include "book/book_xml_css_style_utils.h"
#include "book/book_xml_element_style.h"
#include "book/book_xml_flow_emission.h"
#include "book/book_xml_inline_state.h"
#include "book/book_xml_list_utils.h"
#include "book/book_xml_parser_style_utils.h"
#include "book/book_xml_parser_support.h"
#include "book/book_xml_screen_advance.h"
#include "book/epub_css_class_map.h"
#include "parse.h"
#include "settings/prefs.h"
#include "shared/debug_log.h"
#include "shared/orientation_utils.h"
#include "shared/text_render_layout_utils.h"
#include "ui/text.h"

#include <string.h>

namespace book_xml_inline_handler {

bool HandleNamedInlineElementStart(parsedata_t *p, Text *ts, const char *el,
                                    const char **attr,
                                    const InlineHandlerFns &fns) {
  if (!p || !ts || !el)
    return false;

  // These only style their text, so past the end of the stack they do nothing.
  static const char *const kStyleTags[] = {
      "strong", "b",    "em",  "i",   "u",     "ins", "strike", "s",
      "del",    "sup",  "sub", "code", "tt",   "kbd", "samp"};
  if (p->stacksize >= PARSE_MAX_OPEN_ELEMENTS) {
    for (const char *tag : kStyleTags) {
      if (!strcmp(el, tag)) {
        parse_push(p, TAG_UNKNOWN);
        return true;
      }
    }
  }

  if (!strcmp(el, "strong") || !strcmp(el, "b")) {
    parse_push(p, TAG_STRONG);
    parse_append_page_byte(p, TEXT_BOLD_ON);
    p->pos++;
    p->bold = true;
    ts->SetStyle(book_xml_parser_style_utils::ResolveParsedTextStyle(
        p->bold, p->italic, p->mono));
    return true;
  }
  if (!strcmp(el, "em") || !strcmp(el, "i")) {
    parse_push(p, TAG_EM);
    parse_append_page_byte(p, TEXT_ITALIC_ON);
    p->italic = true;
    ts->SetStyle(book_xml_parser_style_utils::ResolveParsedTextStyle(
        p->bold, p->italic, p->mono));
    return true;
  }
  if (!strcmp(el, "u") || !strcmp(el, "ins")) {
    parse_push(p, TAG_UNDERLINE);
    if (!p->underline) {
      parse_append_page_byte(p, TEXT_UNDERLINE_ON);
      p->underline = true;
      p->underline_style = UNDERLINE_STYLE_SOLID;
      book_xml_parser_style_utils::EmitUnderlineStyleMarker(p, p->underline_style);
    }
    return true;
  }
  if (!strcmp(el, "strike") || !strcmp(el, "s") || !strcmp(el, "del")) {
    parse_push(p, TAG_STRIKETHROUGH);
    if (!p->strikethrough) {
      parse_append_page_byte(p, TEXT_STRIKETHROUGH_ON);
      p->strikethrough = true;
    }
    return true;
  }
  if (!strcmp(el, "sup")) {
    parse_push(p, TAG_SUPERSCRIPT);
    if (!p->superscript) {
      parse_append_page_byte(p, TEXT_SUPERSCRIPT_ON);
      p->superscript = true;
    }
    return true;
  }
  if (!strcmp(el, "sub")) {
    parse_push(p, TAG_SUBSCRIPT);
    if (!p->subscript) {
      parse_append_page_byte(p, TEXT_SUBSCRIPT_ON);
      p->subscript = true;
    }
    return true;
  }
  if (!strcmp(el, "code") || !strcmp(el, "tt") ||
      !strcmp(el, "kbd") || !strcmp(el, "samp")) {
    parse_push(p, TAG_CODE);
    if (!p->mono) {
      parse_append_page_byte(p, TEXT_MONO_ON);
      p->mono = true;
      ts->SetStyle(book_xml_parser_style_utils::ResolveParsedTextStyle(
          p->bold, p->italic, p->mono));
    }
    return true;
  }
  if (!strcmp(el, "ruby")) {
    parse_push(p, TAG_RUBY);
    return true;
  }
  if (!strcmp(el, "rp")) {
    // <rp> provides fallback parens for non-ruby renderers; we add our own
    // around <rt>, so suppress <rp> content entirely.
    parse_push(p, TAG_RP);
    book_xml_parser_support::SetCurrentStackHidden(p, true);
    return true;
  }
  if (!strcmp(el, "rt")) {
    parse_push(p, TAG_RT);
    if (!book_xml_inline_state::HasActiveStackHiddenStyle(p)) {
      // Render annotation as (text) at ~75% size.
      fns.emit_chardata(p, "(", 1);
      ElementState *element = parse_current_element(p);
      if (!element)
        return true;
      const u8 saved_px = ts->GetPixelSize();
      const u8 small_px = (u8)book_xml_parser_style_utils::ClampInlineFontSize(
          p->base_font_size_px, (int)(saved_px * 3 / 4));
      if (small_px != saved_px) {
        element->font_size = small_px;
        element->font_size_restore = saved_px;
        ts->SetPixelSize(small_px);
        parse_append_page_byte(p, TEXT_FONT_SIZE);
        parse_append_page_byte(p, (u32)small_px);
      }
    }
    return true;
  }
  return false;
}

void HandleCssInlineStylingStart(
    parsedata_t *p, Text *ts, const char *el, const char **attr,
    const epub_css_class_map::CssClassMargins &elem_css) {
  if (!p || !ts || !el)
    return;
  // CSS-based emphasis fallback for EPUBs that do not use semantic tags.
  ElementState *element = parse_current_element(p);
  if (!element || !parse_in(p, TAG_BODY))
    return;

  bool style_bold = false;
  bool style_italic = false;
  bool style_underline = false;
  u8 style_underline_style = UNDERLINE_STYLE_SOLID;
  bool style_overline = false;
  bool style_strikethrough = false;
  bool style_superscript = false;
  bool style_subscript = false;
  bool style_no_underline = false;
  bool style_reset_bold = false;
  bool style_reset_italic = false;
  bool style_hidden = false;
  book_xml_css_resolver::ParseElementStyleFlags(
      attr, &style_bold, &style_italic, &style_underline,
      reinterpret_cast<uint8_t *>(&style_underline_style),
      &style_overline, &style_strikethrough,
      &style_superscript, &style_subscript,
      &style_no_underline, &style_reset_bold, &style_reset_italic);
  // Use pre-resolved CSS class properties from elem_css.
  if (!style_superscript) style_superscript = elem_css.superscript;
  if (!style_subscript) style_subscript = elem_css.subscript;
  if (!style_no_underline) style_no_underline = elem_css.no_underline;
  if (!style_underline && elem_css.underline) {
    style_underline = true;
    style_underline_style = elem_css.underline_style;
  }
  if (!style_overline) style_overline = elem_css.overline;
  if (!style_strikethrough) style_strikethrough = elem_css.strikethrough;
  if (!style_reset_bold) style_reset_bold = elem_css.reset_bold;
  if (!style_reset_italic) style_reset_italic = elem_css.reset_italic;
  if (!style_bold) style_bold = elem_css.force_bold;
  if (!style_italic) style_italic = elem_css.force_italic;
  book_xml_css_resolver::ParseElementHiddenFlags(attr, &style_hidden);
  if (elem_css.is_display_none)
    style_hidden = true;

  book_xml_list_utils::ConfigureElementListSemantics(p, attr);
  element->bold = style_bold;
  element->italic = style_italic;
  element->underline = style_underline;
  element->underline_style = style_underline_style;
  element->overline = style_overline;
  element->strikethrough = style_strikethrough;
  element->superscript = style_superscript;
  element->subscript = style_subscript;
  element->hidden = style_hidden;
  element->no_underline = style_no_underline;
  element->reset_bold = style_reset_bold;
  element->reset_italic = style_reset_italic;
  element->text_transform =
      book_xml_element_style::ParseElementTextTransform(attr, elem_css);
  element->white_space =
      book_xml_element_style::ParseElementWhiteSpace(attr, elem_css);

  // Font-size: <small>/<big> and CSS font-size (headings manage their own)
  {
    // <rt> already shrank the font and recorded the size to restore in its
    // element handler; keep that restore instead of clobbering it.
    const bool rt_owns_font_size =
        element->tag == TAG_RT &&
        element->font_size_restore != 0;
    const bool is_heading_el =
        (el[0] == 'h' && el[1] >= '1' && el[1] <= '6' && !el[2]);
    // Scripts are already drawn smaller than the text around them. A publisher
    // size on the same element is that same reduction, not a second one, and
    // would also shorten the line if it wraps there.
    const bool is_script_el =
        element->tag == TAG_SUPERSCRIPT ||
        element->tag == TAG_SUBSCRIPT ||
        ((style_superscript || style_subscript) &&
         !book_xml_parser_support::IsBlockLevelElement(el));
    u8 new_font_px = 0;
    if (!is_heading_el && !is_script_el &&
        book_xml_parser_style_utils::ShouldApplyPublisherFontSizeToElement(el)) {
      book_xml_css_style_utils::FontSizeSpec spec;
      bool has_spec = false;
      // Always honor publisher CSS font-size. Absolute px values are scaled
      // relative to the 16px CSS baseline so the user's font-size preference
      // acts as a global scale factor on all publisher proportions.
      has_spec = book_xml_css_style_utils::TryParseFontSize(
          book_xml_css_resolver::ExtractStyleAttr(attr).c_str(), &spec);
      if (!has_spec &&
          elem_css.font_size.unit !=
              book_xml_css_style_utils::FontSizeSpec::Unit::None) {
        spec = elem_css.font_size;
        has_spec = true;
      }
      // <small>/<big> semantic elements override if no CSS font-size present.
      if (!has_spec) {
        if (!strcmp(el, "small")) {
          spec.unit = book_xml_css_style_utils::FontSizeSpec::Unit::Smaller;
          has_spec = true;
        } else if (!strcmp(el, "big")) {
          spec.unit = book_xml_css_style_utils::FontSizeSpec::Unit::Larger;
          has_spec = true;
        }
      }
      if (has_spec &&
          spec.unit != book_xml_css_style_utils::FontSizeSpec::Unit::None) {
        if (p->base_font_size_px == 0)
          p->base_font_size_px = ts->GetPixelSize();
        const int px = book_xml_css_style_utils::ResolveFontSizePx(
            spec, (int)ts->GetPixelSize(), (int)p->css_px_baseline);
        new_font_px = (u8)book_xml_parser_style_utils::ClampInlineFontSize(
            p->base_font_size_px, px);
        if (new_font_px == ts->GetPixelSize())
          new_font_px = 0;
        // Entering a block-level font-size scope: clear suppress_only so that
        // pending suppress state from outer content does not propagate into
        // the first block element inside this scope.
        // Clear here (not inside `if (new_font_px)`) so that the scope
        // boundary is respected even when the resolved size is clamped to
        // the current value (e.g. user is already at kTextPixelSizeMax).
        if (book_xml_parser_support::IsBlockLevelElement(el)) {
#if defined(DSLIBRIS_DEBUG)
          DBG_LOGF_CAT(p->book->GetStatusReporter(), DBG_LEVEL_TRACE,
            DBG_CAT_LAYOUT,
            "FontScope ENTER[%s] clamp=%d->%d cur_px=%d suppress_only=%d->0 pbl=%d",
            el, (int)ts->GetPixelSize(), new_font_px ? (int)new_font_px : (int)ts->GetPixelSize(),
            (int)ts->GetPixelSize(),
            p->pending.suppress_only ? 1 : 0,
            p->pending.blank_lines);
#endif
          p->pending.suppress_only = false;
        }
      }
    }
    if (new_font_px) {
      element->font_size = new_font_px;
      if (!rt_owns_font_size)
        element->font_size_restore = ts->GetPixelSize();
      ts->SetPixelSize(new_font_px);
      parse_append_page_byte(p, TEXT_FONT_SIZE);
      parse_append_page_byte(p, new_font_px);
    } else if (!rt_owns_font_size) {
      element->font_size = 0;
      element->font_size_restore = 0;
    }
  }

  bool style_changed = false;
  if (style_bold && !style_reset_bold && !p->bold) {
    parse_append_page_byte(p, TEXT_BOLD_ON);
    p->pos++;
    p->bold = true;
    style_changed = true;
  }
  if (style_reset_bold && p->bold) {
    parse_append_page_byte(p, TEXT_BOLD_OFF);
    p->bold = false;
    style_changed = true;
  }
  if (style_italic && !style_reset_italic && !p->italic) {
    parse_append_page_byte(p, TEXT_ITALIC_ON);
    p->italic = true;
    style_changed = true;
  }
  if (style_reset_italic && p->italic) {
    parse_append_page_byte(p, TEXT_ITALIC_OFF);
    p->italic = false;
    style_changed = true;
  }
  if (style_no_underline && p->underline) {
    parse_append_page_byte(p, TEXT_UNDERLINE_OFF);
    p->underline = false;
    p->underline_style = UNDERLINE_STYLE_SOLID;
    style_changed = true;
  }
  if (style_underline && !style_no_underline && !p->underline) {
    parse_append_page_byte(p, TEXT_UNDERLINE_ON);
    p->underline = true;
    p->underline_style = style_underline_style;
    book_xml_parser_style_utils::EmitUnderlineStyleMarker(p, p->underline_style);
    style_changed = true;
  } else if (style_underline && p->underline &&
             p->underline_style != style_underline_style) {
    p->underline_style = style_underline_style;
    book_xml_parser_style_utils::EmitUnderlineStyleMarker(p, p->underline_style);
  }
  if (style_overline && !p->overline) {
    parse_append_page_byte(p, TEXT_OVERLINE_ON);
    p->overline = true;
    style_changed = true;
  }
  if (style_strikethrough && !p->strikethrough) {
    parse_append_page_byte(p, TEXT_STRIKETHROUGH_ON);
    p->strikethrough = true;
    style_changed = true;
  }
  if (style_superscript && !p->superscript) {
    parse_append_page_byte(p, TEXT_SUPERSCRIPT_ON);
    p->superscript = true;
    style_changed = true;
  }
  if (style_subscript && !p->subscript) {
    parse_append_page_byte(p, TEXT_SUBSCRIPT_ON);
    p->subscript = true;
    style_changed = true;
  }
  if (style_changed)
    ts->SetStyle(book_xml_parser_style_utils::ResolveParsedTextStyle(
        p->bold, p->italic, p->mono));

  // Publisher text colour and inline background (inline style beats class).
  {
    const std::string style_attr = book_xml_css_resolver::ExtractStyleAttr(attr);
    u32 color = book_xml_css_style_utils::ParseCssTextColor(style_attr.c_str());
    if (!color)
      color = elem_css.color;
    u32 bg = 0;
    if (!book_xml_parser_support::IsBlockLevelElement(el)) {
      bg = book_xml_css_style_utils::ParseCssBackgroundColor(style_attr.c_str());
      if (!bg)
        bg = elem_css.bg_color;
    }
    // parse_push zeroed this depth; never clobber a parent's entry with 0.
    if (color)
      element->color = color;
    if (bg)
      element->bg_color = bg;
    book_xml_parser_style_utils::SyncParsedColorMarkers(p);
  }
}

void SyncInlineStyleAfterPop(parsedata_t *p, Text *ts) {
  if (!p || !ts || !p->book)
    return;

  const bool any_reset_bold = book_xml_inline_state::HasActiveStackResetBoldStyle(p);
  const bool any_reset_italic = book_xml_inline_state::HasActiveStackResetItalicStyle(p);
  const bool any_no_underline = book_xml_inline_state::HasActiveStackNoUnderlineStyle(p);
  const bool want_bold =
      !any_reset_bold &&
      (parse_in(p, TAG_STRONG) || parse_in(p, TAG_H1) || parse_in(p, TAG_H2) ||
       parse_in(p, TAG_H3) || parse_in(p, TAG_H4) || parse_in(p, TAG_H5) ||
       parse_in(p, TAG_H6) || book_xml_inline_state::HasActiveStackBoldStyle(p));
  const bool want_italic =
      !any_reset_italic &&
      (parse_in(p, TAG_EM) || book_xml_inline_state::HasActiveStackItalicStyle(p));
  const bool want_underline =
      !any_no_underline &&
      (parse_in(p, TAG_UNDERLINE) ||
       book_xml_inline_state::HasActiveStackUnderlineStyle(p));
  const u8 want_underline_style =
      want_underline
          ? book_xml_inline_state::ResolveActiveUnderlineStyle(p)
          : UNDERLINE_STYLE_SOLID;
  const bool want_overline = book_xml_inline_state::HasActiveStackOverlineStyle(p);
  const bool want_strikethrough =
      parse_in(p, TAG_STRIKETHROUGH) ||
      book_xml_inline_state::HasActiveStackStrikethroughStyle(p);
  const bool want_superscript =
      parse_in(p, TAG_SUPERSCRIPT) ||
      book_xml_inline_state::HasActiveStackSuperscriptStyle(p);
  const bool want_subscript =
      parse_in(p, TAG_SUBSCRIPT) ||
      book_xml_inline_state::HasActiveStackSubscriptStyle(p);
  const bool want_mono =
      parse_in(p, TAG_CODE) || parse_in(p, TAG_PRE) ||
      book_xml_inline_state::HasActiveStackMonoStyle(p);

  const bool needs_style_sync =
      p->bold != want_bold || p->italic != want_italic ||
      p->underline != want_underline ||
      (want_underline && p->underline_style != want_underline_style) ||
      p->overline != want_overline ||
      p->strikethrough != want_strikethrough ||
      p->superscript != want_superscript || p->subscript != want_subscript ||
      p->mono != want_mono;

  if (needs_style_sync) {
    book_xml_inline_state::QueueDeferredStyleSync(
        p, want_bold, want_italic, want_underline, want_underline_style,
        want_overline, want_strikethrough, want_superscript, want_subscript,
        want_mono);
    book_xml_flow_emission::ApplyDeferredStyleSync(p, ts);
  }
  book_xml_parser_style_utils::SyncParsedColorMarkers(p);

  const text_render_layout_utils::ReadingScreenMetrics metrics =
      text_render_layout_utils::ResolveReadingScreenMetricsForOrientation(
          p->book->GetOrientation(), p->screen, ts->margin.bottom,
          text_render_layout_utils::ResolveCompactReadingBottomMargin(
              ts->margin.bottom));
  if (!text_render_layout_utils::CurrentLineFitsScreen(
        p->pen.y, ts->GetHeight(), ts->linespacing,
        metrics.max_height,
        text_render_layout_utils::ApplyLineHeightPaginationGuard(
            metrics.bottom_margin, ts->GetHeight()))) {
    book_xml_screen_advance::AdvanceParsedScreen(p);
  }
}

} // namespace book_xml_inline_handler
