#pragma once

#include "book/book_xml_css_style_utils.h"

#include <map>
#include <string>
#include <unordered_map>

namespace epub_css_class_map {

using book_xml_css_style_utils::MarginTopResult;
using book_xml_css_style_utils::TextAlign;
using book_xml_css_style_utils::FontSizeSpec;
using book_xml_css_style_utils::TextTransform;
using book_xml_css_style_utils::WhiteSpaceMode;
using book_xml_css_style_utils::FloatMode;
using book_xml_css_style_utils::ClearMode;

// Properties a rule turns off that have no "off" value of their own.
enum : unsigned char {
  CSS_OFF_HIDDEN = 1,
  CSS_OFF_BLOCK = 2,
  CSS_OFF_SUPERSCRIPT = 4,
  CSS_OFF_SUBSCRIPT = 8,
  CSS_OFF_BREAK_BEFORE = 16,
  CSS_OFF_BREAK_AFTER = 32,
  CSS_OFF_BREAK_INSIDE = 64,
  CSS_OFF_LIST_MARKERS = 128
};

struct CssClassMargins {
  MarginTopResult margin_top;
  MarginTopResult margin_bottom;
  MarginTopResult margin_left;
  MarginTopResult margin_right;
  FontSizeSpec font_size;
  bool hide_list_markers;
  bool has_text_align;
  TextAlign text_align;
  bool has_white_space;
  WhiteSpaceMode white_space;
  bool superscript;
  bool subscript;
  bool page_break_before;
  bool page_break_after;
  bool page_break_inside_avoid;
  bool has_float;
  FloatMode float_mode;
  bool has_clear;
  ClearMode clear_mode;
  bool no_underline;   // text-decoration: none
  bool underline;      // text-decoration[-line]: underline
  unsigned char underline_style;
  bool overline;       // text-decoration[-line]: overline
  bool strikethrough;  // text-decoration[-line]: line-through
  unsigned int color;     // TEXT_COLOR_FLAG | RGB, 0 = unset
  unsigned int bg_color;  // TEXT_COLOR_FLAG | RGB, 0 = unset
  bool force_bold;     // font-weight: bold/bolder/600+
  bool force_italic;   // font-style: italic/oblique
  bool reset_bold;     // font-weight: normal/lighter/100-500
  bool reset_italic;   // font-style: normal
  MarginTopResult text_indent;
  bool has_text_transform;
  TextTransform text_transform;
  bool is_display_block;
  bool is_display_none;
  unsigned char off;  // CSS_OFF_*

  CssClassMargins()
      : hide_list_markers(false), has_text_align(false),
        text_align(TextAlign::Left), has_white_space(false),
        white_space(WhiteSpaceMode::Normal), superscript(false), subscript(false),
        page_break_before(false), page_break_after(false),
        page_break_inside_avoid(false), has_float(false),
        float_mode(FloatMode::None), has_clear(false),
        clear_mode(ClearMode::None),
        no_underline(false), underline(false),
        underline_style(UNDERLINE_STYLE_SOLID), overline(false),
        strikethrough(false), color(0), bg_color(0), force_bold(false), force_italic(false),
        reset_bold(false), reset_italic(false),
        has_text_transform(false), text_transform(TextTransform::None),
        is_display_block(false), is_display_none(false), off(0) {}
};

// Map: bare class name (no '.') or '*tag' for element-type selectors → rules.
// std::unordered_map: lookup is called ~170k+ times per large EPUB parse;
// O(1) hash beats the previous std::map's O(log n) string-compare per node
// by a meaningful margin in the parse hot path.
using CssClassMap = std::unordered_map<std::string, CssClassMargins>;

// Puts `source` on top of `destination`, as a later or more specific rule:
// what it sets replaces, and what it turns off or contradicts is cleared.
void ApplyRule(const CssClassMargins &source, CssClassMargins *destination);

// Puts the on/off declarations of a style="" attribute on top of the rules of
// the sheet. Lengths and colours are read from the attribute where they are used.
void ApplyInlineStyle(const char *style, CssClassMargins *out);

// Parses raw CSS text; populates *out with class selectors that have
// margin-top/bottom rules. Other selectors and properties are skipped.
// Safe with css_text==nullptr or len==0.
void ParseCssIntoClassMap(const char *css_text, size_t len, CssClassMap *out);

// Resolves a raw HTML class="" attribute against the parsed CSS class map.
// Multiple whitespace-separated classes are supported. If several known
// classes match, their top/bottom margins are merged into *out.
bool LookupMarginsForClassAttr(const std::string &class_attr,
                               const CssClassMap &class_map,
                               CssClassMargins *out);

MarginTopResult LookupMarginLeftForClassAttr(const std::string &class_attr,
                                             const CssClassMap &class_map);

MarginTopResult LookupMarginRightForClassAttr(const std::string &class_attr,
                                              const CssClassMap &class_map);

bool LookupHideListMarkersForClassAttr(const std::string &class_attr,
                                       const CssClassMap &class_map);

// Returns true if an element-type selector for tag specifies list-style: none.
bool LookupHideListMarkersForTag(const char *tag, const CssClassMap &class_map);

bool LookupTextAlignForClassAttr(const std::string &class_attr,
                                 const CssClassMap &class_map,
                                 TextAlign *out);

bool LookupFontSizeForClassAttr(const std::string &class_attr,
                                const CssClassMap &class_map,
                                FontSizeSpec *out);

// Returns true if any class in class_attr has a vertical-align:super/sub rule.
// superscript_out and subscript_out are OR-accumulated (never cleared).
bool LookupSuperSubForClassAttr(const std::string &class_attr,
                                const CssClassMap &class_map,
                                bool *superscript_out, bool *subscript_out);

bool LookupPageBreakBeforeForClassAttr(const std::string &class_attr,
                                       const CssClassMap &class_map);

bool LookupPageBreakAfterForClassAttr(const std::string &class_attr,
                                      const CssClassMap &class_map);
bool LookupPageBreakInsideAvoidForClassAttr(const std::string &class_attr,
                                            const CssClassMap &class_map);
bool LookupFloatForClassAttr(const std::string &class_attr,
                             const CssClassMap &class_map,
                             FloatMode *out);
bool LookupClearForClassAttr(const std::string &class_attr,
                             const CssClassMap &class_map,
                             ClearMode *out);

bool LookupNoUnderlineForClassAttr(const std::string &class_attr,
                                   const CssClassMap &class_map);

bool LookupResetBoldForClassAttr(const std::string &class_attr,
                                 const CssClassMap &class_map);

bool LookupResetItalicForClassAttr(const std::string &class_attr,
                                   const CssClassMap &class_map);

// Returns Unit::None if no matching class has text-indent.
MarginTopResult LookupTextIndentForClassAttr(const std::string &class_attr,
                                             const CssClassMap &class_map);

// Returns false if no matching class specifies text-transform.
bool LookupTextTransformForClassAttr(const std::string &class_attr,
                                     const CssClassMap &class_map,
                                     TextTransform *out);

bool LookupWhiteSpaceForClassAttr(const std::string &class_attr,
                                  const CssClassMap &class_map,
                                  WhiteSpaceMode *out);

// Single-pass lookup of ALL CSS properties for a class="" attribute.
// Fills *out with merged values from all matching classes. Returns true if any
// class matched. Use this instead of calling individual Lookup* functions.
// When reset_output is false, merges into *out without clearing first.
bool LookupAllForClassAttr(const char *class_attr,
                           const CssClassMap &class_map,
                           CssClassMargins *out,
                           bool reset_output = true);
bool LookupAllForClassAttr(const std::string &class_attr,
                           const CssClassMap &class_map,
                           CssClassMargins *out,
                           bool reset_output = true);

// Fills *out with CSS rules from element-type selectors (e.g. "p { ... }").
// Resets *out before filling. Returns true if any rule exists for that tag.
bool LookupAllForTag(const char *tag, const CssClassMap &class_map,
                     CssClassMargins *out);

// Merges class rules from class_attr into *out WITHOUT resetting first.
// Call after LookupAllForTag to overlay class rules (higher specificity).
bool MergeClassRulesToStyle(const char *class_attr,
                             const CssClassMap &class_map, CssClassMargins *out);
bool MergeClassRulesToStyle(const std::string &class_attr,
                             const CssClassMap &class_map, CssClassMargins *out);

// Returns true if an element-type selector for tag specifies text-align.
bool LookupTextAlignForTag(const char *tag, const CssClassMap &class_map,
                            TextAlign *out);

// Returns true if an element-type selector for tag specifies font-size.
bool LookupFontSizeForTag(const char *tag, const CssClassMap &class_map,
                           FontSizeSpec *out);

} // namespace epub_css_class_map
