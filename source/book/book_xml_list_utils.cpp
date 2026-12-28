#include "book/book_xml_list_utils.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "book/epub_css_class_map.h"
#include "shared/string_utils.h"

namespace book_xml_list_utils {

namespace {

std::string ToLowerAscii(const char *value) {
  if (!value)
    return std::string();
  std::string out(value);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    if (c >= 'A' && c <= 'Z')
      return (char)(c - 'A' + 'a');
    return (char)c;
  });
  return out;
}

bool ContainsClassToken(const std::string &class_names, const char *token) {
  if (class_names.empty() || !token || !token[0])
    return false;
  return ContainsToken(class_names, ToLowerAscii(token));
}

bool ParseListMarkerHiddenAttr(const char **attr) {
  if (!attr)
    return false;
  for (int i = 0; attr[i]; i += 2) {
    const char *name = attr[i];
    const char *value = attr[i + 1];
    if (!value || !value[0])
      continue;

    if (EqualsAsciiNoCase(name, "style")) {
      const std::string style = ToLowerAscii(value);
      if (style.find("list-style-type:none") != std::string::npos ||
          style.find("list-style-type: none") != std::string::npos ||
          style.find("list-style:none") != std::string::npos ||
          style.find("list-style: none") != std::string::npos) {
        return true;
      }
    } else if (EqualsAsciiNoCase(name, "class")) {
      const std::string class_names = ToLowerAscii(value);
      if (ContainsClassToken(class_names, "simplelist") ||
          ContainsClassToken(class_names, "toc") ||
          ContainsClassToken(class_names, "index")) {
        return true;
      }
    } else if (EqualsAsciiNoCase(name, "data-type")) {
      if (EqualsAsciiNoCase(value, "toc") ||
          EqualsAsciiNoCase(value, "index")) {
        return true;
      }
    }
  }
  return false;
}

ordered_list_style_t ParseOrderedListStyleAttr(const char **attr,
                                               bool *has_explicit_style) {
  if (has_explicit_style)
    *has_explicit_style = false;
  if (!attr)
    return ORDERED_LIST_DECIMAL;
  for (int i = 0; attr[i]; i += 2) {
    const char *name = attr[i];
    const char *value = attr[i + 1];
    if (!value || !value[0])
      continue;
    if (EqualsAsciiNoCase(name, "type")) {
      if (EqualsAsciiNoCase(value, "1")) {
        if (has_explicit_style)
          *has_explicit_style = true;
        return ORDERED_LIST_DECIMAL;
      }
      if (std::strcmp(value, "a") == 0) {
        if (has_explicit_style)
          *has_explicit_style = true;
        return ORDERED_LIST_LOWER_ALPHA;
      }
      if (std::strcmp(value, "A") == 0) {
        if (has_explicit_style)
          *has_explicit_style = true;
        return ORDERED_LIST_UPPER_ALPHA;
      }
      if (std::strcmp(value, "i") == 0) {
        if (has_explicit_style)
          *has_explicit_style = true;
        return ORDERED_LIST_LOWER_ROMAN;
      }
      if (std::strcmp(value, "I") == 0) {
        if (has_explicit_style)
          *has_explicit_style = true;
        return ORDERED_LIST_UPPER_ROMAN;
      }
    } else if (EqualsAsciiNoCase(name, "class")) {
      const std::string class_names = ToLowerAscii(value);
      if (ContainsClassToken(class_names, "orderedlistalpha")) {
        if (has_explicit_style)
          *has_explicit_style = true;
        return ORDERED_LIST_UPPER_ALPHA;
      }
    }
  }
  return ORDERED_LIST_DECIMAL;
}

ordered_list_style_t ResolveDefaultOrderedListStyle(unsigned int depth) {
  if (depth <= 1)
    return ORDERED_LIST_DECIMAL;
  if (depth == 2)
    return ORDERED_LIST_LOWER_ALPHA;
  return ORDERED_LIST_LOWER_ROMAN;
}

std::string BuildAlphabeticOrdinal(unsigned int ordinal, bool uppercase) {
  if (ordinal == 0)
    return std::string("0");
  std::string out;
  while (ordinal > 0) {
    ordinal--;
    const char base = uppercase ? 'A' : 'a';
    out.insert(out.begin(), (char)(base + (ordinal % 26)));
    ordinal /= 26;
  }
  return out;
}

std::string BuildRomanOrdinal(unsigned int ordinal, bool uppercase) {
  struct RomanEntry {
    unsigned int value;
    const char *digits;
  };
  static const RomanEntry kTable[] = {
      {1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"},
      {90, "XC"},  {50, "L"},   {40, "XL"}, {10, "X"},  {9, "IX"},
      {5, "V"},    {4, "IV"},   {1, "I"},
  };

  if (ordinal == 0)
    return std::string("0");

  std::string out;
  for (size_t i = 0; i < sizeof(kTable) / sizeof(kTable[0]); i++) {
    while (ordinal >= kTable[i].value) {
      out += kTable[i].digits;
      ordinal -= kTable[i].value;
    }
  }

  if (!uppercase) {
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
      if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
      return (char)c;
    });
  }
  return out;
}

} // namespace

bool ParseListMarkerHiddenCssClass(const parsedata_t *p, const char **attr) {
  if (!p || !attr)
    return false;
  const char *klass = nullptr, *inline_style = nullptr;
  for (int i = 0; attr[i]; i += 2) {
    if (EqualsAsciiNoCase(attr[i], "class"))
      klass = attr[i + 1];
    else if (EqualsAsciiNoCase(attr[i], "style"))
      inline_style = attr[i + 1];
  }
  epub_css_class_map::CssClassMargins css;
  epub_css_class_map::MergeClassRulesToStyle(klass, p->css_class_map, &css);
  epub_css_class_map::ApplyInlineStyle(inline_style, &css);
  return css.hide_list_markers;
}

void ConfigureElementListSemantics(parsedata_t *p, const char **attr) {
  ElementState *element = parse_current_element(p);
  if (!element)
    return;

  const char *tag = (element->tag == TAG_OL) ? "ol"
                  : (element->tag == TAG_UL) ? "ul" : nullptr;
  const char *klass = nullptr, *inline_style = nullptr;
  for (int i = 0; attr && attr[i]; i += 2) {
    if (EqualsAsciiNoCase(attr[i], "class"))
      klass = attr[i + 1];
    else if (EqualsAsciiNoCase(attr[i], "style"))
      inline_style = attr[i + 1];
  }
  // ol/ul rules, then the class, then style="".
  epub_css_class_map::CssClassMargins css;
  if (tag)
    epub_css_class_map::LookupAllForTag(tag, p->css_class_map, &css);
  epub_css_class_map::MergeClassRulesToStyle(klass, p->css_class_map, &css);
  epub_css_class_map::ApplyInlineStyle(inline_style, &css);
  element->list_marker_hidden =
      ParseListMarkerHiddenAttr(attr) || css.hide_list_markers;

  if (element->tag != TAG_OL)
    return;

  bool has_explicit_style = false;
  ordered_list_style_t style =
      ParseOrderedListStyleAttr(attr, &has_explicit_style);
  if (!has_explicit_style) {
    const unsigned int depth = GetActiveListDepth(p);
    style = ResolveDefaultOrderedListStyle(depth);
  }
  element->ordered_list_style = (u8)style;
}

context_t GetActiveListContext(const parsedata_t *p) {
  if (!p || p->stacksize == 0)
    return TAG_NONE;
  for (int i = (int)p->stacksize - 1; i >= 0; --i) {
    if (p->elements[i].tag == TAG_UL || p->elements[i].tag == TAG_OL)
      return p->elements[i].tag;
  }
  return TAG_NONE;
}

unsigned int GetActiveListDepth(const parsedata_t *p) {
  if (!p || p->stacksize == 0)
    return 0;
  unsigned int depth = 0;
  for (u8 i = 0; i < p->stacksize; i++) {
    if (p->elements[i].tag == TAG_UL || p->elements[i].tag == TAG_OL)
      depth++;
  }
  return depth;
}

ordered_list_style_t GetActiveOrderedListStyle(const parsedata_t *p) {
  if (!p || p->stacksize == 0)
    return ORDERED_LIST_DECIMAL;
  for (int i = (int)p->stacksize - 1; i >= 0; --i) {
    if (p->elements[i].tag != TAG_OL)
      continue;
    return (ordered_list_style_t)p->elements[i].ordered_list_style;
  }
  return ORDERED_LIST_DECIMAL;
}

bool HasSuppressedListMarkerContext(const parsedata_t *p) {
  if (!p || p->stacksize == 0)
    return false;
  for (u8 i = 0; i < p->stacksize; i++) {
    if (p->elements[i].list_marker_hidden)
      return true;
  }
  return false;
}

bool IsInsideListItem(const parsedata_t *p) {
  if (!p || p->stacksize == 0)
    return false;
  for (int i = (int)p->stacksize - 1; i >= 0; --i) {
    if (p->elements[i].tag == TAG_LI)
      return true;
  }
  return false;
}

bool HasPendingListItemContent(const parsedata_t *p) {
  if (!p || p->stacksize == 0)
    return false;
  for (int i = (int)p->stacksize - 1; i >= 0; --i) {
    if (p->elements[i].tag == TAG_LI)
      return p->elements[i].list_item_pending;
  }
  return false;
}

void MarkCurrentListItemPending(parsedata_t *p, bool pending) {
  ElementState *element = parse_current_element(p);
  if (!element || element->tag != TAG_LI)
    return;
  element->list_item_pending = pending;
}

void ConsumePendingListItemContent(parsedata_t *p) {
  if (!p || p->stacksize == 0)
    return;
  for (int i = (int)p->stacksize - 1; i >= 0; --i) {
    if (p->elements[i].tag != TAG_LI)
      continue;
    p->elements[i].list_item_pending = false;
    return;
  }
}

int ResolveNestedListItemIndentPx(unsigned int active_list_depth,
                                  int space_advance) {
  if (active_list_depth <= 1)
    return 0;
  const int base_indent = std::max(12, std::max(0, space_advance) * 3);
  return base_indent * (int)(active_list_depth - 1);
}

unsigned int AdvanceOrderedListOrdinal(parsedata_t *p) {
  if (!p || p->stacksize == 0)
    return 0;
  for (int i = (int)p->stacksize - 1; i >= 0; --i) {
    if (p->elements[i].tag != TAG_OL)
      continue;
    p->elements[i].ordered_list_ordinal++;
    return p->elements[i].ordered_list_ordinal;
  }
  return 0;
}

std::string BuildOrderedListMarker(unsigned int ordinal) {
  return BuildOrderedListMarker(ordinal, ORDERED_LIST_DECIMAL);
}

std::string BuildOrderedListMarker(unsigned int ordinal,
                                   ordered_list_style_t style) {
  std::string prefix;
  switch (style) {
  case ORDERED_LIST_LOWER_ALPHA:
    prefix = BuildAlphabeticOrdinal(ordinal, false);
    break;
  case ORDERED_LIST_UPPER_ALPHA:
    prefix = BuildAlphabeticOrdinal(ordinal, true);
    break;
  case ORDERED_LIST_LOWER_ROMAN:
    prefix = BuildRomanOrdinal(ordinal, false);
    break;
  case ORDERED_LIST_UPPER_ROMAN:
    prefix = BuildRomanOrdinal(ordinal, true);
    break;
  case ORDERED_LIST_DECIMAL:
  default: {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%u", ordinal);
    prefix = buffer;
    break;
  }
  }
  prefix.push_back('.');
  return prefix;
}

} // namespace book_xml_list_utils
