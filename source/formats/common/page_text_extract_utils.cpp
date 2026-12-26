/*
    3dslibris - page_text_extract_utils.cpp

    Helpers to extract plain text lines from parsed pages.
*/

#include "formats/common/page_text_extract_utils.h"

#include "book/page.h"
#include "shared/text_token_constants.h"
#include "shared/text_token_utils.h"
#include "shared/utf8_utils.h"

namespace page_text_extract_utils {

std::vector<std::string> ExtractTextLinesFromPage(Page *page) {
  std::vector<std::string> lines;
  if (!page)
    return lines;
  const u32 *buf = page->GetBuffer();
  const int len = page->GetLength();
  if (!buf || len <= 0)
    return lines;

  std::string line;
  line.reserve((size_t)len);
  int i = 0;
  while (i < len) {
    u32 c = buf[i];
    if (c == '\r' || c == '\n') {
      lines.push_back(line);
      line.clear();
      i++;
      continue;
    }
    if (c == TEXT_IMAGE_CONTEXT_DEFAULT ||
        c == TEXT_IMAGE_LEADING_PARAGRAPH ||
        c == TEXT_IMAGE_FIGURE_WITH_CAPTION) {
      i++;
      continue;
    }
    if (c == TEXT_BOLD_ON || c == TEXT_BOLD_OFF || c == TEXT_ITALIC_ON ||
        c == TEXT_ITALIC_OFF || c == TEXT_UNDERLINE_ON ||
        c == TEXT_UNDERLINE_OFF || c == TEXT_OVERLINE_ON ||
        c == TEXT_OVERLINE_OFF || c == TEXT_STRIKETHROUGH_ON ||
        c == TEXT_STRIKETHROUGH_OFF || c == TEXT_SUPERSCRIPT_ON ||
        c == TEXT_SUPERSCRIPT_OFF || c == TEXT_SUBSCRIPT_ON ||
        c == TEXT_SUBSCRIPT_OFF || c == TEXT_MONO_ON || c == TEXT_MONO_OFF ||
        c == TEXT_HR ||
        c == TEXT_PARAGRAPH_RTL || c == TEXT_PARAGRAPH_LTR || c == 0x00AD) {
      i++;
      continue;
    }
    if (c == TEXT_IMAGE) {
      if (!line.empty()) {
        lines.push_back(line);
        line.clear();
      }
      lines.push_back(std::string());
      if (i + 1 < len)
        i += 2;
      else
        i++;
      continue;
    }
    const unsigned payload = text_token_utils::PayloadWords(c);
    if (payload || text_token_utils::IsLayoutToken(c)) {
      i += 1 + (int)payload;
      continue;
    }
    utf8_utils::AppendUtf8Codepoint(&line, c);
    i++;
  }

  if (!line.empty() || lines.empty())
    lines.push_back(line);
  return lines;
}

std::string ExtractPreviewText(Page *page, size_t max_chars) {
  if (!page || !page->GetBuffer() || page->GetLength() <= 0)
    return "";

  const u32 *buf = page->GetBuffer();
  const int len = page->GetLength();
  std::string out;
  out.reserve(max_chars + 16);
  bool prev_space = false;

  for (int i = 0; i < len && out.size() < max_chars; i++) {
    u32 c = buf[i];

    if (c == TEXT_IMAGE_CONTEXT_DEFAULT ||
        c == TEXT_IMAGE_LEADING_PARAGRAPH ||
        c == TEXT_IMAGE_FIGURE_WITH_CAPTION) {
      continue;
    }
    if (c == TEXT_IMAGE) {
      i += (i + 1 < len) ? 1 : 0;
      if (!prev_space && !out.empty()) {
        out.push_back(' ');
        prev_space = true;
      }
      continue;
    }
    const unsigned payload = text_token_utils::PayloadWords(c);
    if (payload || text_token_utils::IsLayoutToken(c)) {
      i += (int)payload;
      continue;
    }
    if (c == TEXT_BOLD_ON || c == TEXT_BOLD_OFF || c == TEXT_ITALIC_ON ||
        c == TEXT_ITALIC_OFF || c == TEXT_UNDERLINE_ON ||
        c == TEXT_UNDERLINE_OFF || c == TEXT_OVERLINE_ON ||
        c == TEXT_OVERLINE_OFF || c == TEXT_STRIKETHROUGH_ON ||
        c == TEXT_STRIKETHROUGH_OFF || c == TEXT_SUPERSCRIPT_ON ||
        c == TEXT_SUPERSCRIPT_OFF || c == TEXT_SUBSCRIPT_ON ||
        c == TEXT_SUBSCRIPT_OFF || c == TEXT_PARAGRAPH_RTL ||
        c == TEXT_PARAGRAPH_LTR) {
      continue;
    }
    if (c < 0x20) {
      if (!prev_space && !out.empty()) {
        out.push_back(' ');
        prev_space = true;
      }
      continue;
    }

    if (c < 0x80) {
      out.push_back((char)c);
      prev_space = (c == ' ');
    } else {
      char utf8_buf[4];
      int utf8_len = 0;
      if (c < 0x800) {
        utf8_buf[0] = (char)(0xC0 | (c >> 6));
        utf8_buf[1] = (char)(0x80 | (c & 0x3F));
        utf8_len = 2;
      } else if (c < 0x10000) {
        utf8_buf[0] = (char)(0xE0 | (c >> 12));
        utf8_buf[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        utf8_buf[2] = (char)(0x80 | (c & 0x3F));
        utf8_len = 3;
      } else {
        utf8_buf[0] = (char)(0xF0 | (c >> 18));
        utf8_buf[1] = (char)(0x80 | ((c >> 12) & 0x3F));
        utf8_buf[2] = (char)(0x80 | ((c >> 6) & 0x3F));
        utf8_buf[3] = (char)(0x80 | (c & 0x3F));
        utf8_len = 4;
      }
      for (int j = 0; j < utf8_len && out.size() < max_chars; j++)
        out.push_back(utf8_buf[j]);
      prev_space = false;
    }
  }

  return out;
}

} // namespace page_text_extract_utils
