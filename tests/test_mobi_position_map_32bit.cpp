// Chapter and link targets of a MOBI after its text was cleaned up, computed
// with the console's 32-bit size_t.
#include "formats/mobi/mobi_safe_markup_extract.h"

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace mobi_position_map_32bit {
void RemapHtmlToTextAfterCleanup(
    const std::string &text_before_cleanup,
    const std::string &text_after_cleanup,
    std::vector<std::pair<uint32_t, uint32_t>> *html_to_text_map);
}

int main() {
  // About 1 MB of text: a normal novel.
  std::string html;
  for (unsigned i = 0; i < 20000; ++i)
    html += "<p>Some plain words that fill one paragraph of a novel.</p>";
  std::vector<std::pair<uint32_t, uint32_t>> map;
  const std::string before = mobi_safe_markup_extract::ExtractToText(
      html, mobi_safe_markup_extract::InlineImageCallbacks(), &map);
  if (map.size() < 100 || before.size() < 900000) {
    std::fprintf(stderr, "fixture failed: map=%zu text=%zu\n", map.size(),
                 before.size());
    return 1;
  }

  // The cleanup drops one byte per paragraph, evenly along the book, so every
  // position must keep its relative place in the text.
  std::string after;
  for (size_t i = 0; i < before.size(); ++i)
    if (!(before[i] == '\n' && i && before[i - 1] == '\n'))
      after += before[i];

  const std::vector<std::pair<uint32_t, uint32_t>> original = map;
  mobi_position_map_32bit::RemapHtmlToTextAfterCleanup(before, after, &map);

  unsigned wrong = 0;
  size_t first = 0;
  for (size_t i = 0; i < map.size(); ++i) {
    const double expected =
        (double)original[i].second * after.size() / before.size();
    const double error = (double)map[i].second - expected;
    // Two paragraphs of slack: this checks the place, not the exact byte.
    if (error > 120 || error < -120) {
      if (!wrong)
        first = i;
      ++wrong;
    }
  }
  if (wrong) {
    std::fprintf(stderr,
                 "FAIL: %u of %zu positions misplaced; first: text offset %u "
                 "of %zu became %u of %zu\n",
                 wrong, map.size(), original[first].second, before.size(),
                 map[first].second, after.size());
    return 1;
  }
  return 0;
}
