// Amazon KF8 books store the NCX grouped by depth (all roots first, then the
// children, each pointing at its parent with tag 21). The TOC must come out
// in reading order: every parent followed by its children.
#include "formats/mobi/mobi_structured_toc_parser.h"
#include "test_assert.h"

#include <stdint.h>
#include <string.h>

#include <string>
#include <vector>

namespace {

namespace stp = mobi_structured_toc_parser;

void Put32(std::string *s, size_t at, uint32_t v) {
  (*s)[at] = (char)(v >> 24);
  (*s)[at + 1] = (char)(v >> 16);
  (*s)[at + 2] = (char)(v >> 8);
  (*s)[at + 3] = (char)v;
}

std::string Vint(uint32_t v) { // single byte, the high bit ends the number
  return std::string(1, (char)(0x80 | v));
}

struct Item {
  const char *ident;
  uint32_t pos;
  uint32_t level;
  int parent; // entry number in the index, -1: none
};

// Main INDX record + one INDX data record, tags 1 (position), 4 (depth) and
// 21 (parent); titles are the entry identifiers.
void BuildNcx(const std::vector<Item> &items, std::string *raw,
              std::vector<uint32_t> *offsets) {
  std::string main(184, '\0');
  memcpy(&main[0], "INDX", 4);
  Put32(&main, 24, 1); // one data record
  Put32(&main, 180, 184);
  const unsigned char rules[][4] = {{1, 1, 1, 0}, {4, 1, 8, 0}, {21, 1, 16, 0}, {0, 0, 0, 1}};
  std::string tagx("TAGX\0\0\0\0\0\0\0\1", 12);
  Put32(&tagx, 4, 12 + 4 * 4);
  for (size_t i = 0; i < 4; ++i)
    tagx.append((const char *)rules[i], 4);
  main += tagx;

  std::string data(192, '\0');
  memcpy(&data[0], "INDX", 4);
  std::vector<uint16_t> at;
  for (size_t i = 0; i < items.size(); ++i) {
    at.push_back((uint16_t)data.size());
    data += (char)strlen(items[i].ident);
    data += items[i].ident;
    data += (char)(1 | 8 | (items[i].parent >= 0 ? 16 : 0));
    data += Vint(items[i].pos);
    data += Vint(items[i].level);
    if (items[i].parent >= 0)
      data += Vint((uint32_t)items[i].parent);
  }
  Put32(&data, 20, (uint32_t)data.size());
  Put32(&data, 24, (uint32_t)items.size());
  data += "IDXT";
  for (size_t i = 0; i < at.size(); ++i) {
    data += (char)(at[i] >> 8);
    data += (char)at[i];
  }
  raw->clear();
  offsets->clear();
  offsets->push_back(0);
  *raw += main;
  offsets->push_back((uint32_t)raw->size());
  *raw += data;
  offsets->push_back((uint32_t)raw->size());
}

std::string DecodeBytes(const std::string &in, u32) { return in; }
std::string Normalize(const std::string &in) { return in; }
bool Reject(const std::string &) { return false; }

std::vector<stp::MobiStructuredTocEntry> Parse(const std::vector<Item> &items) {
  std::string raw;
  std::vector<uint32_t> offsets;
  BuildNcx(items, &raw, &offsets);
  stp::ParseCallbacks cb;
  cb.decode_bytes_to_utf8 = DecodeBytes;
  cb.normalize_title = Normalize;
  cb.reject_title = Reject;
  std::vector<stp::MobiStructuredTocEntry> out;
  test::ExpectTrue("NCX parses",
                   stp::ParseStructuredToc(raw, offsets, 0, 65001, cb, &out, NULL));
  return out;
}

std::string Titles(const std::vector<stp::MobiStructuredTocEntry> &v) {
  std::string s;
  for (size_t i = 0; i < v.size(); ++i)
    s += (i ? "," : "") + v[i].title;
  return s;
}

} // namespace

int main() {
  // Depth-grouped, as Amazon writes it; entry 2 has no title and is skipped but
  // still counts as an index entry for the parent numbers.
  {
    std::vector<Item> items = {{"A", 10, 0, -1}, {"B", 50, 0, -1}, {"", 0, 0, -1},
                               {"A1", 20, 1, 0}, {"A2", 30, 1, 0}, {"B1", 60, 1, 1}};
    const std::vector<stp::MobiStructuredTocEntry> toc = Parse(items);
    test::ExpectStrEq("children follow their parent", Titles(toc).c_str(), "A,A1,A2,B,B1");
    test::ExpectEq("levels kept", toc[1].level, 1);
    test::ExpectEq("positions kept", (int)toc[3].pos, 50);
  }
  // Already in reading order: untouched.
  {
    std::vector<Item> items = {{"A", 10, 0, -1}, {"A1", 20, 1, 0}, {"B", 50, 0, -1}, {"B1", 60, 1, 2}};
    test::ExpectStrEq("depth-first input is unchanged", Titles(Parse(items)).c_str(), "A,A1,B,B1");
  }
  // Three levels and a dangling parent number: the orphan stays a root, in place.
  {
    std::vector<Item> items = {{"A", 10, 0, -1}, {"Z", 90, 0, -1}, {"A1", 20, 1, 0}, {"A1a", 25, 2, 2},
                               {"Orphan", 95, 1, 77}};
    test::ExpectStrEq("nested and orphan entries", Titles(Parse(items)).c_str(), "A,A1,A1a,Z,Orphan");
  }
  // A parent loop must not hang or drop entries.
  {
    std::vector<Item> items = {{"P", 10, 0, 1}, {"Q", 20, 0, 0}, {"R", 30, 0, -1}};
    const std::vector<stp::MobiStructuredTocEntry> toc = Parse(items);
    test::ExpectEq("parent cycle keeps every entry", (int)toc.size(), 3);
  }
  printf("PASS: NCX entries come out in reading order\n");
  return 0;
}
