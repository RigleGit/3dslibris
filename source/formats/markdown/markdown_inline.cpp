#include "formats/markdown/markdown_inline.h"

#include "shared/text_token_constants.h"

#include <ctype.h>
#include <string>

namespace markdown_parser {
namespace {

void AppendStyleToken(std::string *out, unsigned char token) {
  if (out)
    out->push_back((char)token);
}

bool IsAsciiPunct(char c) {
  unsigned char u = (unsigned char)c;
  return u < 128 && ispunct(u);
}

bool IsWordChar(const std::string &s, size_t pos) {
  return pos < s.size() && isalnum((unsigned char)s[pos]);
}

bool CanOpenDelimiter(const std::string &s, size_t pos, size_t len) {
  if (pos + len >= s.size())
    return false;
  if (isspace((unsigned char)s[pos + len]))
    return false;
  // "snake_case" and "a_b_c" are not emphasis.
  if (s[pos] == '_' && pos > 0 && IsWordChar(s, pos - 1))
    return false;
  return true;
}

bool CanCloseDelimiter(const std::string &s, size_t pos, size_t len) {
  if (pos == 0)
    return false;
  if (isspace((unsigned char)s[pos - 1]))
    return false;
  if (s[pos] == '_' && IsWordChar(s, pos + len))
    return false;
  return true;
}

// True when a backtick at `pos` has a closing backtick later in the line.
size_t FindCodeClose(const std::string &s, size_t pos) {
  return s.find('`', pos + 1);
}

// True when a closer for a run of `len` copies of `ch` exists at or after
// `from`, skipping escapes and code spans.
bool HasCloser(const std::string &s, size_t from, char ch, size_t len) {
  for (size_t j = from; j < s.size();) {
    char c = s[j];
    if (c == '\\' && j + 1 < s.size() && IsAsciiPunct(s[j + 1])) {
      j += 2;
      continue;
    }
    if (c == '`') {
      size_t close = FindCodeClose(s, j);
      if (close != std::string::npos) {
        j = close + 1;
        continue;
      }
    }
    if (c == ch) {
      size_t run = 1;
      while (j + run < s.size() && s[j + run] == ch)
        run++;
      if (run == len && CanCloseDelimiter(s, j, run))
        return true;
      j += run;
      continue;
    }
    j++;
  }
  return false;
}

} // namespace

std::string ConvertInlineMarkdown(const std::string &in) {
  std::string out;
  out.reserve(in.size());
  bool bold = false;
  bool italic = false;
  bool mono = false;
  char bold_ch = 0;
  char italic_ch = 0;

  for (size_t i = 0; i < in.size(); i++) {
    char c = in[i];
    if (mono) {
      if (c == '`') {
        AppendStyleToken(&out, TEXT_MONO_OFF);
        mono = false;
      } else {
        out.push_back(c);
      }
      continue;
    }
    if (c == '\\' && i + 1 < in.size() && IsAsciiPunct(in[i + 1])) {
      out.push_back(in[++i]);
      continue;
    }
    if (c == '`') {
      if (FindCodeClose(in, i) != std::string::npos) {
        AppendStyleToken(&out, TEXT_MONO_ON);
        mono = true;
        continue;
      }
      out.push_back(c);
      continue;
    }
    const bool emph = (c == '*' || c == '_');
    if (emph && i + 2 < in.size() && in[i + 1] == c && in[i + 2] == c &&
        ((bold && italic && bold_ch == c && italic_ch == c &&
          CanCloseDelimiter(in, i, 3)) ||
         (!bold && !italic && CanOpenDelimiter(in, i, 3) &&
          HasCloser(in, i + 3, c, 3)))) {
      AppendStyleToken(&out, italic ? TEXT_ITALIC_OFF : TEXT_ITALIC_ON);
      AppendStyleToken(&out, bold ? TEXT_BOLD_OFF : TEXT_BOLD_ON);
      italic = !italic;
      bold = !bold;
      italic_ch = bold_ch = italic ? c : 0;
      i += 2;
      continue;
    }
    if (emph && i + 1 < in.size() && in[i + 1] == c &&
        !(i + 2 < in.size() && in[i + 2] == c) &&
        ((bold && bold_ch == c && CanCloseDelimiter(in, i, 2)) ||
         (!bold && CanOpenDelimiter(in, i, 2) && HasCloser(in, i + 2, c, 2)))) {
      AppendStyleToken(&out, bold ? TEXT_BOLD_OFF : TEXT_BOLD_ON);
      bold = !bold;
      bold_ch = bold ? c : 0;
      i++;
      continue;
    }
    if (emph && !(i + 1 < in.size() && in[i + 1] == c) &&
        !(i > 0 && in[i - 1] == c) &&
        ((italic && italic_ch == c && CanCloseDelimiter(in, i, 1)) ||
         (!italic && CanOpenDelimiter(in, i, 1) && HasCloser(in, i + 1, c, 1)))) {
      AppendStyleToken(&out, italic ? TEXT_ITALIC_OFF : TEXT_ITALIC_ON);
      italic = !italic;
      italic_ch = italic ? c : 0;
      continue;
    }
    if (c == '[') {
      size_t close = in.find(']', i + 1);
      if (close != std::string::npos && close + 1 < in.size() &&
          in[close + 1] == '(') {
        size_t end = in.find(')', close + 2);
        if (end != std::string::npos) {
          out.append(ConvertInlineMarkdown(in.substr(i + 1, close - i - 1)));
          i = end;
          continue;
        }
      }
    }
    if (c == '!' && i + 1 < in.size() && in[i + 1] == '[') {
      size_t close = in.find(']', i + 2);
      if (close != std::string::npos && close + 1 < in.size() &&
          in[close + 1] == '(') {
        size_t end = in.find(')', close + 2);
        if (end != std::string::npos) {
          out.append(ConvertInlineMarkdown(in.substr(i + 2, close - i - 2)));
          i = end;
          continue;
        }
      }
    }
    out.push_back(c);
  }

  if (mono)
    AppendStyleToken(&out, TEXT_MONO_OFF);
  if (italic)
    AppendStyleToken(&out, TEXT_ITALIC_OFF);
  if (bold)
    AppendStyleToken(&out, TEXT_BOLD_OFF);
  return out;
}

} // namespace markdown_parser
