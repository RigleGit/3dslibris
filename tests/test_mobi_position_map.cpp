#include "formats/mobi/mobi_position_map.h"
#include "formats/mobi/mobi_text_cleanup.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

void ExpectEqU32(const char *label, uint32_t actual, uint32_t expected) {
  if (actual != expected)
    Fail(std::string(label) + ": unexpected integer value");
}

void ExpectEqSize(const char *label, size_t actual, size_t expected) {
  if (actual != expected)
    Fail(std::string(label) + ": unexpected size value");
}

void ExpectTrue(const char *label, bool value) {
  if (!value)
    Fail(std::string(label) + ": expected true");
}

void TestSimpleDeletionRemap() {
  std::vector<std::pair<uint32_t, uint32_t>> map;
  map.push_back(std::make_pair(0u, 0u));
  map.push_back(std::make_pair(8u, 8u));
  mobi_position_map::RemapHtmlToTextAfterCleanup("abcXXdef", "abcdef", &map);
  ExpectEqU32("simple last entry", map.back().second, 6u);
}

void TestFallbackWhenExactRemapCollapses() {
  std::vector<std::pair<uint32_t, uint32_t>> map;
  map.push_back(std::make_pair(0u, 0u));
  map.push_back(std::make_pair(6u, 4096u));
  map.push_back(std::make_pair(12u, 8192u));

  std::string before(8192, 'a');
  std::string after(4096, 'b');
  mobi_position_map::RemapHtmlToTextAfterCleanup(before, after, &map);

  ExpectEqU32("fallback last entry", map.back().second, 4096u);
  ExpectTrue("fallback monotonic", map[1].second <= map[2].second);
}

void TestLooksUsableForToc() {
  std::vector<std::pair<uint32_t, uint32_t>> good_map;
  good_map.push_back(std::make_pair(0u, 0u));
  good_map.push_back(std::make_pair(100u, 5000u));
  std::vector<uint32_t> cursors;
  cursors.push_back(0u);
  cursors.push_back(4200u);
  ExpectTrue("good toc map usable",
             mobi_position_map::LooksUsableForToc(good_map, cursors));

  std::vector<std::pair<uint32_t, uint32_t>> bad_map;
  bad_map.push_back(std::make_pair(0u, 0u));
  bad_map.push_back(std::make_pair(100u, 1186u));
  ExpectTrue("bad toc map unusable",
             !mobi_position_map::LooksUsableForToc(bad_map, cursors));

  // A map that ends a few bytes short of the paginated text (seen on a 4 MB
  // book: 1918818 vs 1918838) is still usable; one that lost its tail is not.
  std::vector<std::pair<uint32_t, uint32_t>> short_map;
  short_map.push_back(std::make_pair(0u, 0u));
  short_map.push_back(std::make_pair(2671021u, 1918818u));
  std::vector<uint32_t> long_cursors;
  long_cursors.push_back(0u);
  long_cursors.push_back(1918838u);
  ExpectTrue("map a few bytes short stays usable",
             mobi_position_map::LooksUsableForToc(short_map, long_cursors));
  short_map[1].second = 1850000u;
  ExpectTrue("map 3% short is unusable",
             !mobi_position_map::LooksUsableForToc(short_map, long_cursors));
}

void TestAdaptiveSamplingIntervals() {
  ExpectEqSize("small sample interval",
               mobi_position_map::HtmlSampleIntervalForTextBytes(256 * 1024),
               256u);
  ExpectEqSize("threshold sample interval",
               mobi_position_map::HtmlSampleIntervalForTextBytes(1024 * 1024),
               512u);
  ExpectEqSize("large sample interval",
               mobi_position_map::HtmlSampleIntervalForTextBytes(5 * 1024 * 1024),
               512u);
}

// The extractor samples every few hundred bytes and adds no closing sample.
// Cleanup removes text unevenly (here only from the first half), so chapters
// must follow the text itself, not a proportional guess.
void TestCleanedTextKeepsExactPositions() {
  std::string before;
  std::vector<size_t> words;
  for (int i = 0; i < 4000; ++i) {
    char word[32];
    snprintf(word, sizeof(word), "w%04dcontinues", i);
    words.push_back(before.size());
    before += word;
    if (i % 9 == 8)
      before += i < 2000 ? " \r\n \t \n " : "\n";
    else if (i % 7 == 3 && i < 2000)
      before += "-\n";
    else
      before += " ";
    if (i < 2000)
      before += "ma\xC3\x83\xC2\xB1" "ana ";
  }
  const std::string after = mobi_text_cleanup::FixBrokenParagraphWraps(
      mobi_text_cleanup::RepairCommonMojibake(before));
  ExpectTrue("cleanup shortens the text", after.size() + 4000 < before.size());

  std::vector<std::pair<uint32_t, uint32_t>> map;
  for (size_t t = 0; t < before.size(); t += 256)
    map.push_back(std::make_pair((uint32_t)(t * 2), (uint32_t)t));
  const std::vector<std::pair<uint32_t, uint32_t>> original = map;
  mobi_position_map::RemapHtmlToTextAfterCleanup(before, after, &map);

  long worst = 0;
  size_t next_word = 0;
  for (size_t i = 0; i < original.size(); ++i) {
    while (next_word < words.size() && words[next_word] < original[i].second)
      ++next_word;
    if (next_word == words.size())
      break;
    ExpectTrue("sample keeps its html offset", map[i].first == original[i].first);
    const size_t found = after.find(before.substr(words[next_word], 5));
    ExpectTrue("word survives cleanup", found != std::string::npos);
    const long expected =
        (long)found - (long)(words[next_word] - original[i].second);
    worst = std::max(worst, std::labs((long)map[i].second - expected));
  }
  printf("worst position error: %ld bytes of %zu\n", worst, after.size());
  ExpectTrue("positions follow the cleaned text", worst <= 16);
  ExpectTrue("map still reaches the end of the text",
             map.back().second == after.size());
}

} // namespace

int main() {
  TestCleanedTextKeepsExactPositions();
  TestSimpleDeletionRemap();
  TestFallbackWhenExactRemapCollapses();
  TestLooksUsableForToc();
  TestAdaptiveSamplingIntervals();
  return 0;
}
