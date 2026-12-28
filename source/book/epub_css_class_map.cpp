#include "book/epub_css_class_map.h"

#include "book/book_xml_css_style_utils.h"
#include "book/epub_css_tokenizer.h"
#include "shared/string_utils.h"

#include <string.h>
#include <vector>

namespace epub_css_class_map {

namespace {

template <typename Fn>
static bool ForEachClass(const char *class_attr,
                         const CssClassMap &class_map, Fn fn) {
  if (!class_attr || !*class_attr || class_map.empty())
    return false;
  const size_t len = strlen(class_attr);
  size_t pos = 0;
  std::string class_name;
  while (pos < len) {
    while (pos < len &&
           (class_attr[pos] == ' ' || class_attr[pos] == '\t' ||
            class_attr[pos] == '\r' || class_attr[pos] == '\n'))
      ++pos;
    const size_t start = pos;
    while (pos < len && epub_css_tokenizer::IsIdentChar(class_attr[pos]))
      ++pos;
    if (pos == start) { if (pos < len) ++pos; continue; }
    class_name.assign(class_attr + start, pos - start);
    CssClassMap::const_iterator it = class_map.find(class_name);
    if (it != class_map.end() && fn(it->second))
      return true;
  }
  return false;
}

template <typename Fn>
static bool ForEachClass(const std::string &class_attr,
                         const CssClassMap &class_map, Fn fn) {
  return ForEachClass(class_attr.c_str(), class_map, fn);
}

static bool IsHidingListStyle(const std::string &block) {
  return ContainsNoCase(block, "list-style-type:none") ||
         ContainsNoCase(block, "list-style-type: none") ||
         ContainsNoCase(block, "list-style:none") ||
         ContainsNoCase(block, "list-style: none");
}

// Lower-case value of the last `property` declaration, or "" if there is none.
static std::string Declared(const char *block, const char *property) {
  std::string value;
  if (!book_xml_css_style_utils::FindDeclarationValue(block, property, &value))
    return std::string();
  return Trim(value);
}

// The declarations that switch something on or off.
static void ParseSwitches(const std::string &block, CssClassMargins *rule) {
  const char *b = block.c_str();
  book_xml_css_style_utils::InlineStyleFlags isf{};
  book_xml_css_style_utils::ParseInlineStyleFlags(b, &isf);
  rule->force_bold = isf.bold;
  rule->force_italic = isf.italic;
  rule->reset_bold = isf.reset_bold;
  rule->reset_italic = isf.reset_italic;
  rule->no_underline = isf.no_underline;
  rule->underline = isf.underline;
  if (isf.underline)
    rule->underline_style = isf.underline_style;
  rule->overline = isf.overline;
  rule->strikethrough = isf.strikethrough;

  rule->is_display_block = ContainsNoCase(block, "display:block") ||
                           ContainsNoCase(block, "display: block");
  rule->is_display_none = ContainsNoCase(block, "display:none") ||
                          ContainsNoCase(block, "display: none");
  const std::string display = Declared(b, "display");
  if (!display.empty() && display.compare(0, 4, "none") != 0) {
    if (!rule->is_display_none)
      rule->off |= CSS_OFF_HIDDEN;
    if (!rule->is_display_block && display != "block")
      rule->off |= CSS_OFF_BLOCK;
  }

  rule->superscript = ContainsNoCase(block, "vertical-align:super") ||
                      ContainsNoCase(block, "vertical-align: super");
  rule->subscript = ContainsNoCase(block, "vertical-align:sub") ||
                    ContainsNoCase(block, "vertical-align: sub");
  if (!Declared(b, "vertical-align").empty() && !rule->superscript &&
      !rule->subscript)
    rule->off |= CSS_OFF_SUPERSCRIPT | CSS_OFF_SUBSCRIPT;

  rule->page_break_before = book_xml_css_style_utils::HasPageBreakBefore(b);
  rule->page_break_after = book_xml_css_style_utils::HasPageBreakAfter(b);
  rule->page_break_inside_avoid =
      book_xml_css_style_utils::HasPageBreakInsideAvoid(b);
  if (!rule->page_break_before && (!Declared(b, "page-break-before").empty() ||
                                   !Declared(b, "break-before").empty()))
    rule->off |= CSS_OFF_BREAK_BEFORE;
  if (!rule->page_break_after && (!Declared(b, "page-break-after").empty() ||
                                  !Declared(b, "break-after").empty()))
    rule->off |= CSS_OFF_BREAK_AFTER;
  if (!rule->page_break_inside_avoid &&
      (!Declared(b, "page-break-inside").empty() ||
       !Declared(b, "break-inside").empty()))
    rule->off |= CSS_OFF_BREAK_INSIDE;

  rule->hide_list_markers = IsHidingListStyle(block);
  const std::string list = Declared(b, "list-style") +
                           Declared(b, "list-style-type");
  if (!rule->hide_list_markers && !list.empty() &&
      list.find("none") == std::string::npos)
    rule->off |= CSS_OFF_LIST_MARKERS;

  rule->text_transform = book_xml_css_style_utils::ParseTextTransform(b);
  rule->has_text_transform = rule->text_transform != TextTransform::None ||
                             Declared(b, "text-transform") == "none";
}

// Adds what `source` sets, keeping both sides of a contradiction.
static void AccumulateRule(const CssClassMargins &src, CssClassMargins *out) {
  if (src.margin_top.unit != MarginTopResult::Unit::None) out->margin_top = src.margin_top;
  if (src.margin_bottom.unit != MarginTopResult::Unit::None) out->margin_bottom = src.margin_bottom;
  if (src.margin_left.unit != MarginTopResult::Unit::None) out->margin_left = src.margin_left;
  if (src.margin_right.unit != MarginTopResult::Unit::None) out->margin_right = src.margin_right;
  if (src.font_size.unit != FontSizeSpec::Unit::None) out->font_size = src.font_size;
  if (src.hide_list_markers) out->hide_list_markers = true;
  if (src.has_text_align) { out->has_text_align = true; out->text_align = src.text_align; }
  if (src.has_white_space) { out->has_white_space = true; out->white_space = src.white_space; }
  if (src.superscript) out->superscript = true;
  if (src.subscript) out->subscript = true;
  if (src.page_break_before) out->page_break_before = true;
  if (src.page_break_after) out->page_break_after = true;
  if (src.page_break_inside_avoid) out->page_break_inside_avoid = true;
  if (src.has_float) { out->has_float = true; out->float_mode = src.float_mode; }
  if (src.has_clear) { out->has_clear = true; out->clear_mode = src.clear_mode; }
  if (src.no_underline) out->no_underline = true;
  if (src.underline) { out->underline = true; out->underline_style = src.underline_style; }
  if (src.overline) out->overline = true;
  if (src.strikethrough) out->strikethrough = true;
  if (src.color) out->color = src.color;
  if (src.bg_color) out->bg_color = src.bg_color;
  if (src.force_bold) out->force_bold = true;
  if (src.force_italic) out->force_italic = true;
  if (src.reset_bold) out->reset_bold = true;
  if (src.reset_italic) out->reset_italic = true;
  if (src.text_indent.unit != MarginTopResult::Unit::None) out->text_indent = src.text_indent;
  if (src.has_text_transform) { out->has_text_transform = true; out->text_transform = src.text_transform; }
  if (src.is_display_block) out->is_display_block = true;
  if (src.is_display_none) out->is_display_none = true;
  out->off |= src.off;
}

} // namespace

void ApplyRule(const CssClassMargins &src, CssClassMargins *out) {
  if (!out)
    return;
  // First drop what the new rule turns off or contradicts.
  if (src.off & CSS_OFF_HIDDEN) out->is_display_none = false;
  if (src.off & CSS_OFF_BLOCK) out->is_display_block = false;
  if (src.off & CSS_OFF_SUPERSCRIPT) out->superscript = false;
  if (src.off & CSS_OFF_SUBSCRIPT) out->subscript = false;
  if (src.off & CSS_OFF_BREAK_BEFORE) out->page_break_before = false;
  if (src.off & CSS_OFF_BREAK_AFTER) out->page_break_after = false;
  if (src.off & CSS_OFF_BREAK_INSIDE) out->page_break_inside_avoid = false;
  if (src.off & CSS_OFF_LIST_MARKERS) out->hide_list_markers = false;
  if (src.is_display_none) { out->is_display_block = false; out->off &= ~CSS_OFF_HIDDEN; }
  if (src.is_display_block) { out->is_display_none = false; out->off &= ~CSS_OFF_BLOCK; }
  if (src.superscript) { out->subscript = false; out->off &= ~CSS_OFF_SUPERSCRIPT; }
  if (src.subscript) { out->superscript = false; out->off &= ~CSS_OFF_SUBSCRIPT; }
  if (src.page_break_before) out->off &= ~CSS_OFF_BREAK_BEFORE;
  if (src.page_break_after) out->off &= ~CSS_OFF_BREAK_AFTER;
  if (src.page_break_inside_avoid) out->off &= ~CSS_OFF_BREAK_INSIDE;
  if (src.hide_list_markers) out->off &= ~CSS_OFF_LIST_MARKERS;
  if (src.force_bold) out->reset_bold = false;
  if (src.reset_bold) out->force_bold = false;
  if (src.force_italic) out->reset_italic = false;
  if (src.reset_italic) out->force_italic = false;
  if (src.underline || src.overline || src.strikethrough) out->no_underline = false;
  if (src.no_underline)
    out->underline = out->overline = out->strikethrough = false;
  AccumulateRule(src, out);
}

void ApplyInlineStyle(const char *style, CssClassMargins *out) {
  if (!style || !style[0] || !out)
    return;
  CssClassMargins rule;
  ParseSwitches(style, &rule);
  // An inline display:block does not promote an element to a block.
  rule.is_display_block = false;
  ApplyRule(rule, out);
}

void ParseCssIntoClassMap(const char *css_text, size_t len, CssClassMap *out) {
  if (!css_text || len == 0 || !out)
    return;

  size_t pos = 0;
  while (pos < len) {
    epub_css_tokenizer::SkipWhitespace(css_text, len, &pos);
    if (pos >= len)
      break;

    if (pos + 1 < len && css_text[pos] == '/' && css_text[pos + 1] == '*') {
      epub_css_tokenizer::SkipBlockComment(css_text, len, &pos);
      continue;
    }

    size_t selector_start = pos;
    epub_css_tokenizer::SkipToChar(css_text, len, &pos, '{');
    if (pos >= len || css_text[pos] != '{')
      break;
    std::string selector_list(css_text + selector_start, pos - selector_start);
    std::vector<std::string> class_names;
    std::vector<std::string> element_names;
    epub_css_tokenizer::ParseSelectorList(selector_list, &class_names, &element_names);
    ++pos;

    size_t block_start = pos;
    epub_css_tokenizer::SkipToChar(css_text, len, &pos, '}');
    size_t block_end = pos;
    if (pos < len)
      ++pos;

    if (class_names.empty() && element_names.empty())
      continue;

    std::string block(css_text + block_start, block_end - block_start);
    const char *b = block.c_str();

    using book_xml_css_style_utils::ParseMarginBottom;
    using book_xml_css_style_utils::ParseMarginLeft;
    using book_xml_css_style_utils::ParseMarginRight;
    using book_xml_css_style_utils::ParseMarginTop;
    using book_xml_css_style_utils::TryParseTextAlign;

    CssClassMargins rule;
    rule.margin_top = ParseMarginTop(b);
    rule.margin_bottom = ParseMarginBottom(b);
    rule.margin_left = ParseMarginLeft(b);
    rule.margin_right = ParseMarginRight(b);
    rule.has_text_align = TryParseTextAlign(b, &rule.text_align);
    rule.has_white_space =
        book_xml_css_style_utils::TryParseWhiteSpace(b, &rule.white_space);
    rule.has_float =
        book_xml_css_style_utils::TryParseFloat(b, &rule.float_mode);
    rule.has_clear =
        book_xml_css_style_utils::TryParseClear(b, &rule.clear_mode);
    book_xml_css_style_utils::TryParseFontSize(b, &rule.font_size);
    rule.color = book_xml_css_style_utils::ParseCssTextColor(b);
    rule.bg_color = book_xml_css_style_utils::ParseCssBackgroundColor(b);
    rule.text_indent = book_xml_css_style_utils::ParseTextIndent(b);
    ParseSwitches(block, &rule);

    const bool any_prop =
        rule.margin_top.unit != MarginTopResult::Unit::None ||
        rule.margin_bottom.unit != MarginTopResult::Unit::None ||
        rule.margin_left.unit != MarginTopResult::Unit::None ||
        rule.margin_right.unit != MarginTopResult::Unit::None ||
        rule.font_size.unit != FontSizeSpec::Unit::None ||
        rule.hide_list_markers || rule.has_text_align ||
        rule.has_white_space || rule.has_float || rule.has_clear ||
        rule.superscript || rule.subscript || rule.page_break_before ||
        rule.page_break_after || rule.page_break_inside_avoid || rule.color ||
        rule.bg_color || rule.no_underline || rule.underline ||
        rule.overline || rule.strikethrough || rule.force_bold ||
        rule.force_italic || rule.reset_bold || rule.reset_italic ||
        rule.text_indent.unit != MarginTopResult::Unit::None ||
        rule.has_text_transform || rule.is_display_block ||
        rule.is_display_none || rule.off;

    if (any_prop) {
      for (size_t i = 0; i < class_names.size(); i++)
        ApplyRule(rule, &(*out)[class_names[i]]);

      // Element selectors: stored under sentinel key "*" + tag_name.
      for (size_t i = 0; i < element_names.size(); i++) {
        std::string key("*");
        key += element_names[i];
        ApplyRule(rule, &(*out)[key]);
      }
    }
  }
}

bool LookupMarginsForClassAttr(const std::string &class_attr,
                               const CssClassMap &class_map,
                               CssClassMargins *out) {
  if (!out)
    return false;
  *out = CssClassMargins{};
  bool found_any = false;
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.margin_top.unit != MarginTopResult::Unit::None) out->margin_top = m.margin_top;
    if (m.margin_bottom.unit != MarginTopResult::Unit::None) out->margin_bottom = m.margin_bottom;
    if (m.margin_left.unit != MarginTopResult::Unit::None) out->margin_left = m.margin_left;
    if (m.margin_right.unit != MarginTopResult::Unit::None) out->margin_right = m.margin_right;
    found_any = true;
    return false;
  });
  return found_any;
}

bool LookupHideListMarkersForClassAttr(const std::string &class_attr,
                                       const CssClassMap &class_map) {
  return ForEachClass(class_attr, class_map,
    [](const CssClassMargins &m) { return m.hide_list_markers; });
}

bool LookupTextAlignForClassAttr(const std::string &class_attr,
                                 const CssClassMap &class_map,
                                 TextAlign *out) {
  if (!out)
    return false;
  bool found = false;
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.has_text_align) { *out = m.text_align; found = true; }
    return false;
  });
  return found;
}

bool LookupFontSizeForClassAttr(const std::string &class_attr,
                                const CssClassMap &class_map,
                                FontSizeSpec *out) {
  if (!out)
    return false;
  bool found = false;
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.font_size.unit != FontSizeSpec::Unit::None) { *out = m.font_size; found = true; }
    return false;
  });
  return found;
}

bool LookupSuperSubForClassAttr(const std::string &class_attr,
                                const CssClassMap &class_map,
                                bool *superscript_out, bool *subscript_out) {
  bool found = false;
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (superscript_out && m.superscript) { *superscript_out = true; found = true; }
    if (subscript_out && m.subscript) { *subscript_out = true; found = true; }
    return false;
  });
  return found;
}

bool LookupPageBreakBeforeForClassAttr(const std::string &class_attr,
                                       const CssClassMap &class_map) {
  return ForEachClass(class_attr, class_map,
    [](const CssClassMargins &m) { return m.page_break_before; });
}

bool LookupPageBreakAfterForClassAttr(const std::string &class_attr,
                                      const CssClassMap &class_map) {
  return ForEachClass(class_attr, class_map,
    [](const CssClassMargins &m) { return m.page_break_after; });
}

bool LookupPageBreakInsideAvoidForClassAttr(const std::string &class_attr,
                                            const CssClassMap &class_map) {
  return ForEachClass(class_attr, class_map,
    [](const CssClassMargins &m) { return m.page_break_inside_avoid; });
}

bool LookupFloatForClassAttr(const std::string &class_attr,
                             const CssClassMap &class_map,
                             FloatMode *out) {
  if (!out)
    return false;
  bool found = false;
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.has_float) { *out = m.float_mode; found = true; }
    return false;
  });
  return found;
}

bool LookupClearForClassAttr(const std::string &class_attr,
                             const CssClassMap &class_map,
                             ClearMode *out) {
  if (!out)
    return false;
  bool found = false;
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.has_clear) { *out = m.clear_mode; found = true; }
    return false;
  });
  return found;
}

bool LookupNoUnderlineForClassAttr(const std::string &class_attr,
                                   const CssClassMap &class_map) {
  return ForEachClass(class_attr, class_map,
    [](const CssClassMargins &m) { return m.no_underline; });
}

bool LookupWhiteSpaceForClassAttr(const std::string &class_attr,
                                  const CssClassMap &class_map,
                                  WhiteSpaceMode *out) {
  if (!out)
    return false;
  bool found = false;
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.has_white_space) { *out = m.white_space; found = true; }
    return false;
  });
  return found;
}

bool LookupResetBoldForClassAttr(const std::string &class_attr,
                                 const CssClassMap &class_map) {
  return ForEachClass(class_attr, class_map,
    [](const CssClassMargins &m) { return m.reset_bold; });
}

MarginTopResult LookupTextIndentForClassAttr(const std::string &class_attr,
                                             const CssClassMap &class_map) {
  MarginTopResult result{};
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.text_indent.unit != MarginTopResult::Unit::None) {
      result = m.text_indent;
      return true;
    }
    return false;
  });
  return result;
}

bool LookupTextTransformForClassAttr(const std::string &class_attr,
                                     const CssClassMap &class_map,
                                     TextTransform *out) {
  if (!out)
    return false;
  bool found = false;
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.has_text_transform) { *out = m.text_transform; found = true; }
    return false;
  });
  return found;
}

bool LookupResetItalicForClassAttr(const std::string &class_attr,
                                   const CssClassMap &class_map) {
  return ForEachClass(class_attr, class_map,
    [](const CssClassMargins &m) { return m.reset_italic; });
}

MarginTopResult LookupMarginLeftForClassAttr(const std::string &class_attr,
                                             const CssClassMap &class_map) {
  MarginTopResult result{};
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.margin_left.unit != MarginTopResult::Unit::None) {
      result = m.margin_left;
      return true;
    }
    return false;
  });
  return result;
}

MarginTopResult LookupMarginRightForClassAttr(const std::string &class_attr,
                                              const CssClassMap &class_map) {
  MarginTopResult result{};
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &m) {
    if (m.margin_right.unit != MarginTopResult::Unit::None) {
      result = m.margin_right;
      return true;
    }
    return false;
  });
  return result;
}

bool LookupAllForClassAttr(const char *class_attr,
                           const CssClassMap &class_map,
                           CssClassMargins *out,
                           bool reset_output) {
  if (!out)
    return false;
  if (reset_output)
    *out = CssClassMargins{};
  if (!class_attr || !*class_attr || class_map.empty())
    return false;

  // The map keeps no order between classes, so their contradictions are left
  // for the parser to resolve (hidden, normal and no underline win).
  CssClassMargins classes;
  bool found_any = false;
  ForEachClass(class_attr, class_map, [&](const CssClassMargins &src) {
    AccumulateRule(src, &classes);
    found_any = true;
    return false;
  });
  if (found_any)
    ApplyRule(classes, out);
  return found_any;
}

bool LookupAllForClassAttr(const std::string &class_attr,
                           const CssClassMap &class_map,
                           CssClassMargins *out, bool reset_output) {
  return LookupAllForClassAttr(class_attr.c_str(), class_map, out, reset_output);
}

bool LookupAllForTag(const char *tag, const CssClassMap &class_map,
                     CssClassMargins *out) {
  if (!out)
    return false;
  *out = CssClassMargins{};
  if (!tag || !tag[0] || class_map.empty())
    return false;
  const size_t tag_len = strlen(tag);
  if (tag_len >= 63)
    return false;
  char key_buf[64];
  key_buf[0] = '*';
  memcpy(key_buf + 1, tag, tag_len + 1);
  CssClassMap::const_iterator it =
      class_map.find(std::string(key_buf, tag_len + 1));
  if (it == class_map.end())
    return false;
  *out = it->second;
  return true;
}

bool MergeClassRulesToStyle(const char *class_attr,
                             const CssClassMap &class_map, CssClassMargins *out) {
  return LookupAllForClassAttr(class_attr, class_map, out, false);
}

bool MergeClassRulesToStyle(const std::string &class_attr,
                             const CssClassMap &class_map, CssClassMargins *out) {
  return LookupAllForClassAttr(class_attr, class_map, out, false);
}

bool LookupTextAlignForTag(const char *tag, const CssClassMap &class_map,
                            TextAlign *out) {
  if (!tag || !tag[0] || !out || class_map.empty())
    return false;
  const size_t tag_len = strlen(tag);
  if (tag_len >= 63)
    return false;
  char key_buf[64];
  key_buf[0] = '*';
  memcpy(key_buf + 1, tag, tag_len + 1);
  CssClassMap::const_iterator it =
      class_map.find(std::string(key_buf, tag_len + 1));
  if (it == class_map.end() || !it->second.has_text_align)
    return false;
  *out = it->second.text_align;
  return true;
}

bool LookupFontSizeForTag(const char *tag, const CssClassMap &class_map,
                           FontSizeSpec *out) {
  if (!tag || !tag[0] || !out || class_map.empty())
    return false;
  const size_t tag_len = strlen(tag);
  if (tag_len >= 63)
    return false;
  char key_buf[64];
  key_buf[0] = '*';
  memcpy(key_buf + 1, tag, tag_len + 1);
  CssClassMap::const_iterator it =
      class_map.find(std::string(key_buf, tag_len + 1));
  if (it == class_map.end() ||
      it->second.font_size.unit == FontSizeSpec::Unit::None)
    return false;
  *out = it->second.font_size;
  return true;
}

bool LookupHideListMarkersForTag(const char *tag,
                                  const CssClassMap &class_map) {
  if (!tag || !tag[0] || class_map.empty())
    return false;
  const size_t tag_len = strlen(tag);
  if (tag_len >= 63)
    return false;
  char key_buf[64];
  key_buf[0] = '*';
  memcpy(key_buf + 1, tag, tag_len + 1);
  CssClassMap::const_iterator it =
      class_map.find(std::string(key_buf, tag_len + 1));
  return it != class_map.end() && it->second.hide_list_markers;
}

} // namespace epub_css_class_map
