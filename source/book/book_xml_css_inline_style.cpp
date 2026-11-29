// Inline text formatting CSS properties: bold, italic, underline, font-size,
// text-transform. Block layout properties are in book_xml_css_style_utils.cpp.

#include "book/book_xml_css_style_utils.h"

#include "shared/string_utils.h"

#include <cstring>
#include <string>

namespace book_xml_css_style_utils {

namespace {

bool HasTextDecorationKeyword(const std::string &style_lc,
                              const char *keyword) {
  if (!keyword || !keyword[0])
    return false;
  const bool mentions_text_decoration =
      style_lc.find("text-decoration") != std::string::npos ||
      style_lc.find("text-decoration-line") != std::string::npos;
  return mentions_text_decoration &&
         style_lc.find(keyword) != std::string::npos;
}

unsigned char ParseUnderlineStyle(const std::string &style_lc) {
  const bool mentions_text_decoration =
      style_lc.find("text-decoration") != std::string::npos ||
      style_lc.find("text-decoration-line") != std::string::npos ||
      style_lc.find("text-decoration-style") != std::string::npos;
  if (!mentions_text_decoration)
    return UNDERLINE_STYLE_SOLID;
  if (style_lc.find("wavy") != std::string::npos)
    return UNDERLINE_STYLE_WAVY;
  if (style_lc.find("dashed") != std::string::npos)
    return UNDERLINE_STYLE_DASHED;
  if (style_lc.find("dotted") != std::string::npos)
    return UNDERLINE_STYLE_DOTTED;
  if (style_lc.find("double") != std::string::npos)
    return UNDERLINE_STYLE_DOUBLE;
  return UNDERLINE_STYLE_SOLID;
}

bool ParseNumberX100(const std::string &lc, size_t *pos, int *out_value_x100) {
  if (!pos || !out_value_x100)
    return false;

  size_t p = *pos;
  while (p < lc.size() && lc[p] == ' ')
    p++;

  int whole = 0;
  bool have_whole = false;
  while (p < lc.size() && lc[p] >= '0' && lc[p] <= '9') {
    whole = whole * 10 + (lc[p] - '0');
    have_whole = true;
    p++;
  }

  int frac = 0;
  int frac_digits = 0;
  if (p < lc.size() && lc[p] == '.') {
    p++;
    while (p < lc.size() && lc[p] >= '0' && lc[p] <= '9') {
      if (frac_digits < 2) {
        frac = frac * 10 + (lc[p] - '0');
        frac_digits++;
      }
      p++;
    }
  }

  if (!have_whole && frac_digits == 0)
    return false;

  if (frac_digits == 0)
    frac = 0;
  else if (frac_digits == 1)
    frac *= 10;

  *out_value_x100 = whole * 100 + frac;
  *pos = p;
  return true;
}

int RoundDivInt(int num, int den) {
  if (den <= 0)
    return 0;
  if (num >= 0)
    return (num + den / 2) / den;
  return (num - den / 2) / den;
}

int HexDigitValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

struct NamedColor { const char *name; unsigned int rgb; };
const NamedColor kNamedColors[] = {
    {"black", 0x000000}, {"white", 0xFFFFFF}, {"red", 0xFF0000},
    {"green", 0x008000}, {"blue", 0x0000FF}, {"yellow", 0xFFFF00},
    {"orange", 0xFFA500}, {"purple", 0x800080}, {"gray", 0x808080},
    {"grey", 0x808080}, {"silver", 0xC0C0C0}, {"maroon", 0x800000},
    {"olive", 0x808000}, {"lime", 0x00FF00}, {"aqua", 0x00FFFF},
    {"cyan", 0x00FFFF}, {"teal", 0x008080}, {"navy", 0x000080},
    {"fuchsia", 0xFF00FF}, {"magenta", 0xFF00FF}, {"brown", 0xA52A2A},
    {"pink", 0xFFC0CB}, {"gold", 0xFFD700}, {"crimson", 0xDC143C},
    {"darkred", 0x8B0000}, {"darkgreen", 0x006400}, {"darkblue", 0x00008B},
    {"darkgray", 0xA9A9A9}, {"darkgrey", 0xA9A9A9}, {"lightgray", 0xD3D3D3},
    {"lightgrey", 0xD3D3D3}, {"indigo", 0x4B0082}, {"violet", 0xEE82EE},
};

// Reads one rgb() channel at *pos; advances past the number, an optional '%'
// and any separators. Returns -1 on a parse error.
int ParseRgbChannel(const std::string &s, size_t *pos) {
  size_t p = *pos;
  while (p < s.size() && (s[p] == ' ' || s[p] == ',' || s[p] == '/')) p++;
  if (p >= s.size() || s[p] == ')') return -1;
  int whole = 0, frac = 0, frac_digits = 0;
  bool any = false;
  while (p < s.size() && s[p] >= '0' && s[p] <= '9') {
    whole = whole * 10 + (s[p] - '0');
    if (whole > 100000) whole = 100000;
    any = true;
    p++;
  }
  if (p < s.size() && s[p] == '.') {
    p++;
    while (p < s.size() && s[p] >= '0' && s[p] <= '9') {
      if (frac_digits < 2) { frac = frac * 10 + (s[p] - '0'); frac_digits++; }
      p++;
    }
    if (frac_digits == 1) frac *= 10;
  }
  if (!any && frac_digits == 0) return -1;
  int x100 = whole * 100 + frac;
  if (p < s.size() && s[p] == '%') {
    p++;
    x100 = x100 * 255 / 100;
  }
  *pos = p;
  int v = (x100 + 50) / 100;
  return v > 255 ? 255 : v;
}

// Extracts the value of the last `prop:` declaration at a property boundary
// (so `color` never matches `background-color`). Value is lowercased and cut
// at ';', '}' or '!'.
bool FindDeclarationValue(const char *style, const char *prop,
                          std::string *out) {
  if (!style || !prop || !out)
    return false;
  const std::string lc = ToLowerAscii(std::string(style));
  const size_t plen = strlen(prop);
  bool found = false;
  size_t pos = 0;
  while ((pos = lc.find(prop, pos)) != std::string::npos) {
    const size_t at = pos;
    pos += plen;
    if (at > 0) {
      const char before = lc[at - 1];
      if (before != ';' && before != '{' && before != ' ' && before != '\t' &&
          before != '\n' && before != '\r')
        continue;
    }
    size_t v = pos;
    while (v < lc.size() && (lc[v] == ' ' || lc[v] == '\t')) v++;
    if (v >= lc.size() || lc[v] != ':')
      continue;
    v++;
    size_t end = v;
    int depth = 0;
    while (end < lc.size()) {
      const char c = lc[end];
      if (c == '(') depth++;
      else if (c == ')' && depth > 0) depth--;
      else if (depth == 0 && (c == ';' || c == '}' || c == '!')) break;
      end++;
    }
    *out = lc.substr(v, end - v);
    found = true;
  }
  return found;
}

} // namespace

unsigned int ParseCssColorValue(const char *value, size_t len) {
  if (!value || len == 0)
    return 0;
  std::string s = ToLowerAscii(std::string(value, len));
  size_t b = 0, e = s.size();
  while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\n' || s[b] == '\r')) b++;
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\n' || s[e - 1] == '\r')) e--;
  s = s.substr(b, e - b);
  if (s.empty())
    return 0;
  if (s[0] == '#') {
    const size_t n = s.size() - 1;
    int d[8];
    if (n != 3 && n != 4 && n != 6 && n != 8)
      return 0;
    for (size_t i = 0; i < n; i++) {
      d[i] = HexDigitValue(s[1 + i]);
      if (d[i] < 0) return 0;
    }
    unsigned int r, g, bl;
    int alpha = 15;
    if (n == 3 || n == 4) {
      r = d[0] * 17; g = d[1] * 17; bl = d[2] * 17;
      if (n == 4) alpha = d[3];
    } else {
      r = d[0] * 16 + d[1]; g = d[2] * 16 + d[3]; bl = d[4] * 16 + d[5];
      if (n == 8) alpha = d[6] * 16 + d[7];
    }
    if (alpha == 0)
      return 0;
    return TEXT_COLOR_FLAG | (r << 16) | (g << 8) | bl;
  }
  if (s.compare(0, 4, "rgb(") == 0 || s.compare(0, 5, "rgba(") == 0) {
    size_t pos = s.find('(') + 1;
    int c[3];
    for (int i = 0; i < 3; i++) {
      c[i] = ParseRgbChannel(s, &pos);
      if (c[i] < 0) return 0;
    }
    // Optional alpha: a zero alpha is invisible, treat as no colour.
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == ',' || s[pos] == '/')) pos++;
    if (pos < s.size() && s[pos] != ')') {
      const int a = ParseRgbChannel(s, &pos);
      if (a == 0) return 0;
    }
    return TEXT_COLOR_FLAG | ((unsigned int)c[0] << 16) |
           ((unsigned int)c[1] << 8) | (unsigned int)c[2];
  }
  for (size_t i = 0; i < sizeof(kNamedColors) / sizeof(kNamedColors[0]); i++)
    if (s == kNamedColors[i].name)
      return TEXT_COLOR_FLAG | kNamedColors[i].rgb;
  return 0;
}

unsigned int ParseCssTextColor(const char *style) {
  std::string v;
  if (!FindDeclarationValue(style, "color", &v))
    return 0;
  return ParseCssColorValue(v.c_str(), v.size());
}

unsigned int ParseCssBackgroundColor(const char *style) {
  std::string v;
  if (FindDeclarationValue(style, "background-color", &v))
    return ParseCssColorValue(v.c_str(), v.size());
  if (!FindDeclarationValue(style, "background", &v))
    return 0;
  // Shorthand: first whitespace-separated token (outside parentheses) that is
  // a colour. url(...) and gradients are skipped.
  size_t i = 0;
  while (i < v.size()) {
    while (i < v.size() && (v[i] == ' ' || v[i] == '\t' || v[i] == '\n')) i++;
    size_t start = i;
    int depth = 0;
    while (i < v.size()) {
      if (v[i] == '(') depth++;
      else if (v[i] == ')' && depth > 0) depth--;
      else if (depth == 0 && (v[i] == ' ' || v[i] == '\t' || v[i] == '\n')) break;
      i++;
    }
    if (i > start) {
      const unsigned int col = ParseCssColorValue(v.c_str() + start, i - start);
      if (col)
        return col;
    }
  }
  return 0;
}

void ParseInlineStyleFlags(const char *style, InlineStyleFlags *out) {
  if (!style || !out)
    return;

  const std::string style_lc = ToLowerAscii(std::string(style));

  if (ContainsNoCase(style_lc, "font-style:italic") ||
      ContainsNoCase(style_lc, "font-style: italic") ||
      ContainsNoCase(style_lc, "font-style:oblique") ||
      ContainsNoCase(style_lc, "font-style: oblique") ||
      ContainsNoCase(style_lc, "font:italic") ||
      ContainsNoCase(style_lc, "font: italic") ||
      ContainsNoCase(style_lc, "font:oblique") ||
      ContainsNoCase(style_lc, "font: oblique")) {
    out->italic = true;
  }

  if (ContainsNoCase(style_lc, "font-weight:bold") ||
      ContainsNoCase(style_lc, "font-weight: bold") ||
      ContainsNoCase(style_lc, "font-weight:bolder") ||
      ContainsNoCase(style_lc, "font-weight: bolder") ||
      ContainsNoCase(style_lc, "font-weight:600") ||
      ContainsNoCase(style_lc, "font-weight: 600") ||
      ContainsNoCase(style_lc, "font-weight:700") ||
      ContainsNoCase(style_lc, "font-weight: 700") ||
      ContainsNoCase(style_lc, "font-weight:800") ||
      ContainsNoCase(style_lc, "font-weight: 800") ||
      ContainsNoCase(style_lc, "font-weight:900") ||
      ContainsNoCase(style_lc, "font-weight: 900") ||
      ContainsNoCase(style_lc, "font:bold") ||
      ContainsNoCase(style_lc, "font: bold")) {
    out->bold = true;
  }

  if (HasTextDecorationKeyword(style_lc, "underline")) {
    out->underline = true;
    out->underline_style = ParseUnderlineStyle(style_lc);
  }
  if (HasTextDecorationKeyword(style_lc, "overline"))
    out->overline = true;
  if (HasTextDecorationKeyword(style_lc, "line-through"))
    out->strikethrough = true;

  if (ContainsNoCase(style_lc, "vertical-align:super") ||
      ContainsNoCase(style_lc, "vertical-align: super")) {
    out->superscript = true;
  }

  if (ContainsNoCase(style_lc, "vertical-align:sub") ||
      ContainsNoCase(style_lc, "vertical-align: sub")) {
    out->subscript = true;
  }

  // text-decoration: none (find property then check value is "none")
  {
    size_t p2 = 0;
    while (p2 < style_lc.size()) {
      p2 = style_lc.find("text-decoration", p2);
      if (p2 == std::string::npos) break;
      size_t colon = style_lc.find(':', p2);
      if (colon == std::string::npos) break;
      size_t v = colon + 1;
      while (v < style_lc.size() && style_lc[v] == ' ') v++;
      if (style_lc.compare(v, 4, "none") == 0) {
        out->no_underline = true;
        break;
      }
      p2++;
    }
  }

  if (ContainsNoCase(style_lc, "font-weight:normal") ||
      ContainsNoCase(style_lc, "font-weight: normal") ||
      ContainsNoCase(style_lc, "font-weight:lighter") ||
      ContainsNoCase(style_lc, "font-weight: lighter") ||
      ContainsNoCase(style_lc, "font-weight:100") ||
      ContainsNoCase(style_lc, "font-weight: 100") ||
      ContainsNoCase(style_lc, "font-weight:200") ||
      ContainsNoCase(style_lc, "font-weight: 200") ||
      ContainsNoCase(style_lc, "font-weight:300") ||
      ContainsNoCase(style_lc, "font-weight: 300") ||
      ContainsNoCase(style_lc, "font-weight:400") ||
      ContainsNoCase(style_lc, "font-weight: 400") ||
      ContainsNoCase(style_lc, "font-weight:500") ||
      ContainsNoCase(style_lc, "font-weight: 500")) {
    out->reset_bold = true;
  }

  if (ContainsNoCase(style_lc, "font-style:normal") ||
      ContainsNoCase(style_lc, "font-style: normal")) {
    out->reset_italic = true;
  }
}

bool TryParseFontSize(const char *style, FontSizeSpec *out) {
  if (!out || !style || !style[0])
    return false;

  const std::string lc = ToLowerAscii(std::string(style));
  const std::string prop = "font-size:";
  size_t pos = lc.find(prop);
  if (pos == std::string::npos)
    return false;

  pos += prop.size();
  while (pos < lc.size() && lc[pos] == ' ')
    pos++;

  if (lc.compare(pos, 7, "smaller") == 0) {
    out->unit = FontSizeSpec::Unit::Smaller;
    out->value_x100 = 0;
    out->is_keyword = true;
    return true;
  }
  if (lc.compare(pos, 6, "larger") == 0) {
    out->unit = FontSizeSpec::Unit::Larger;
    out->value_x100 = 0;
    out->is_keyword = true;
    return true;
  }
  // Absolute keyword sizes — stored as Percent relative to base font.
  // Order: longer prefixes first to avoid xx-large matching x-large.
  if (lc.compare(pos, 8, "xx-large") == 0) {
    out->unit = FontSizeSpec::Unit::Percent; out->value_x100 = 20000; out->is_keyword = true; return true;
  }
  if (lc.compare(pos, 7, "x-large") == 0) {
    out->unit = FontSizeSpec::Unit::Percent; out->value_x100 = 15000; out->is_keyword = true; return true;
  }
  if (lc.compare(pos, 5, "large") == 0) {
    out->unit = FontSizeSpec::Unit::Percent; out->value_x100 = 12500; out->is_keyword = true; return true;
  }
  if (lc.compare(pos, 6, "medium") == 0) {
    out->unit = FontSizeSpec::Unit::Percent; out->value_x100 = 10000; out->is_keyword = true; return true;
  }
  if (lc.compare(pos, 8, "xx-small") == 0) {
    out->unit = FontSizeSpec::Unit::Percent; out->value_x100 = 5000;  out->is_keyword = true; return true;
  }
  if (lc.compare(pos, 7, "x-small") == 0) {
    out->unit = FontSizeSpec::Unit::Percent; out->value_x100 = 6250;  out->is_keyword = true; return true;
  }
  if (lc.compare(pos, 5, "small") == 0) {
    out->unit = FontSizeSpec::Unit::Percent; out->value_x100 = 8000;  out->is_keyword = true; return true;
  }

  int value_x100 = 0;
  if (!ParseNumberX100(lc, &pos, &value_x100))
    return false;

  while (pos < lc.size() && lc[pos] == ' ')
    pos++;

  if (pos + 2 < lc.size() && lc[pos] == 'r' && lc[pos + 1] == 'e' &&
      lc[pos + 2] == 'm') {
    out->unit = FontSizeSpec::Unit::Rem;
  } else if (pos + 1 < lc.size() && lc[pos] == 'e' && lc[pos + 1] == 'm') {
    out->unit = FontSizeSpec::Unit::Em;
  } else if (pos + 1 < lc.size() && lc[pos] == 'p' && lc[pos + 1] == 'x') {
    out->unit = FontSizeSpec::Unit::Px;
  } else if (pos + 1 < lc.size() && lc[pos] == 'p' && lc[pos + 1] == 't') {
    // 1pt = 4/3 px; value_x100 is in units of hundredths of px.
    out->unit = FontSizeSpec::Unit::Px;
    out->value_x100 = (value_x100 * 4 + 1) / 3;
    return true;
  } else if (pos < lc.size() && lc[pos] == '%') {
    out->unit = FontSizeSpec::Unit::Percent;
  } else {
    return false;
  }

  out->value_x100 = value_x100;
  return true;
}

int ResolveFontSizePx(const FontSizeSpec &spec, int base_px, int css_baseline_px) {
  if (css_baseline_px <= 0)
    css_baseline_px = 16;
  switch (spec.unit) {
  case FontSizeSpec::Unit::Px:
    // Scale publisher px relative to the publisher's body baseline so that
    // the user's font-size preference acts as a global scale factor.
    return RoundDivInt(spec.value_x100 * base_px, css_baseline_px * 100);
  case FontSizeSpec::Unit::Percent:
    return RoundDivInt(base_px * spec.value_x100, 10000);
  case FontSizeSpec::Unit::Em:
  case FontSizeSpec::Unit::Rem:
    return RoundDivInt(base_px * spec.value_x100, 100);
  case FontSizeSpec::Unit::Smaller:
    return RoundDivInt(base_px * 100, 120);
  case FontSizeSpec::Unit::Larger:
    return RoundDivInt(base_px * 120, 100);
  case FontSizeSpec::Unit::None:
  default:
    return base_px;
  }
}

TextTransform ParseTextTransform(const char *style) {
  if (!style || !style[0])
    return TextTransform::None;
  const std::string lc = ToLowerAscii(std::string(style));
  const std::string key = "text-transform:";
  size_t pos = lc.find(key);
  if (pos == std::string::npos)
    return TextTransform::None;
  pos += key.size();
  while (pos < lc.size() && lc[pos] == ' ')
    pos++;
  if (lc.compare(pos, 9, "uppercase") == 0) return TextTransform::Uppercase;
  if (lc.compare(pos, 9, "lowercase") == 0) return TextTransform::Lowercase;
  if (lc.compare(pos, 10, "capitalize") == 0) return TextTransform::Capitalize;
  return TextTransform::None;
}

} // namespace book_xml_css_style_utils
