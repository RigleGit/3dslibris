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

typedef std::vector<std::pair<uint32_t, uint32_t>> Map;

static bool KeepsRelativePlace(const char *label, const std::string &before,
                               const std::string &after, const Map &original) {
  Map map = original;
  mobi_position_map_32bit::RemapHtmlToTextAfterCleanup(before, after, &map);
  if (map.size() < original.size()) {
    std::fprintf(stderr, "FAIL: %s: samples were lost\n", label);
    return false;
  }
  unsigned wrong = 0;
  size_t first = 0;
  // The remap may add a closing sample after the original ones.
  for (size_t i = 0; i < original.size(); ++i) {
    const double expected =
        (double)original[i].second * after.size() / before.size();
    const double error = (double)map[i].second - expected;
    // The proportional map sends the last sample to the end of the text, up
    // to one sampling interval away.
    const double slack = i + 1 == original.size() ? 600 : 120;
    if (error > slack || error < -slack) {
      if (!wrong)
        first = i;
      ++wrong;
    }
  }
  if (wrong)
    std::fprintf(stderr,
                 "FAIL: %s: %u of %zu positions misplaced; first: text offset "
                 "%u of %zu became %u of %zu\n",
                 label, wrong, original.size(), original[first].second,
                 before.size(), map[first].second, after.size());
  return !wrong;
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

  // Text that cannot be matched falls back to the proportional map, whose
  // product passes 32 bits.
  const std::string unrelated(after.size(), '#');
  const bool matched = KeepsRelativePlace("matched text", before, after, map);
  const bool scaled = KeepsRelativePlace("scaled text", before, unrelated, map);
  return matched && scaled ? 0 : 1;
}
