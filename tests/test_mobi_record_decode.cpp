#include "formats/mobi/mobi_record_decode.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

void Expect(bool condition, const char *message) {
  if (!condition)
    Fail(message);
}

void ExpectEq(const std::string &label, const std::string &actual,
              const std::string &expected) {
  if (actual != expected) {
    Fail(label + ": expected [" + expected + "], got [" + actual + "]");
  }
}

void ExpectEqU32(const std::string &label, uint32_t actual, uint32_t expected) {
  if (actual != expected) {
    Fail(label + ": expected " + std::to_string(expected) + ", got " +
         std::to_string(actual));
  }
}

void WriteBE16(std::string *buf, size_t offset, uint16_t value) {
  (*buf)[offset + 0] = (char)((value >> 8) & 0xFF);
  (*buf)[offset + 1] = (char)(value & 0xFF);
}

void WriteBE32(std::string *buf, size_t offset, uint32_t value) {
  (*buf)[offset + 0] = (char)((value >> 24) & 0xFF);
  (*buf)[offset + 1] = (char)((value >> 16) & 0xFF);
  (*buf)[offset + 2] = (char)((value >> 8) & 0xFF);
  (*buf)[offset + 3] = (char)(value & 0xFF);
}

void TestParseRecord0HeaderUsesWholeRecordOffsets() {
  std::string rec0(248, '\0');
  WriteBE16(&rec0, 0, 17480);
  WriteBE32(&rec0, 4, 123456);
  WriteBE16(&rec0, 8, 42);
  memcpy(&rec0[16], "MOBI", 4);
  WriteBE32(&rec0, 20, 232);
  WriteBE32(&rec0, 28, 65001);
  WriteBE32(&rec0, 84, 0x456);
  WriteBE32(&rec0, 88, 19);
  WriteBE32(&rec0, 108, 0x292);
  WriteBE32(&rec0, 112, 0x21);
  WriteBE32(&rec0, 116, 3);
  WriteBE32(&rec0, 240, 7);
  WriteBE32(&rec0, 244, 0x28F);

  mobi_record_decode::MobiRecord0Header header;
  Expect(mobi_record_decode::ParseRecord0Header((const uint8_t *)rec0.data(),
                                                rec0.size(), &header),
         "ParseRecord0Header should succeed");
  ExpectEqU32("compression", header.compression, 17480);
  ExpectEqU32("text_len", header.text_len, 123456);
  ExpectEqU32("text_rec_count", header.text_rec_count, 42);
  ExpectEqU32("encoding", header.encoding, 65001);
  ExpectEqU32("title_offset", header.title_offset, 0x456);
  ExpectEqU32("title_length", header.title_length, 19);
  ExpectEqU32("resource_start", header.resource_start, 0x292);
  ExpectEqU32("huffcdic_record_index", header.huffcdic_record_index, 0x21);
  ExpectEqU32("num_huffcdic_records", header.num_huffcdic_records, 3);
  ExpectEqU32("trailing_flags", header.trailing_flags, 7);
  ExpectEqU32("encryption default", header.encryption, 0);
  ExpectEqU32("file_version default", header.file_version, 0);
  ExpectEqU32("indx_index", header.indx_index, 0x28F);
}

void TestTrailingEntryHelpers() {
  ExpectEqU32("count bits set", (uint32_t)mobi_record_decode::CountBitsSet(14),
              3);
  ExpectEqU32("varlen from end",
              mobi_record_decode::GetVarLenFromEnd(
                  (const uint8_t *)"abcXY\x83", 6),
              3);

  ExpectEq("remove trailing varlen entry",
           mobi_record_decode::RemoveTrailingEntries(
               (const uint8_t *)"abcXY\x83", 6, 2),
           "abc");
  ExpectEq("remove trailing multibyte bytes",
           mobi_record_decode::RemoveTrailingEntries(
               (const uint8_t *)"abc12\x02", 6, 1),
           "abc");
}

// Runs the merge to the end, one record per step, as MOBI preparation does.
bool MergeAll(const std::string &raw, const std::vector<uint32_t> &offsets,
              const mobi_record_decode::MobiRecord0Header &header,
              std::string *merged) {
  mobi_record_decode::MergeSession session;
  if (!session.Begin(&raw, &offsets, header, merged))
    return false;
  int result;
  do {
    result = session.Step();
  } while (result > 0);
  return result == 0;
}

void TestMergedTextWithTrailingFlags() {
  std::string raw = "HEADER";
  raw += "abcXY";
  raw.push_back((char)0x83);
  std::vector<uint32_t> offsets;
  offsets.push_back(0);
  offsets.push_back(6);
  offsets.push_back((uint32_t)raw.size());

  mobi_record_decode::MobiRecord0Header header;
  header.compression = 1;
  header.text_len = 3;
  header.text_rec_count = 1;
  header.trailing_flags = 2;

  std::string merged;
  Expect(MergeAll(raw, offsets, header, &merged),
         "MergeSession raw should succeed");
  ExpectEq("build merged text strips trailing entry", merged, "abc");
}

void TestMergedTextWithPalmDoc() {
  std::string raw = "HEADER";
  raw.push_back((char)0xC1);
  raw.push_back('B');
  raw.push_back('C');
  std::vector<uint32_t> offsets;
  offsets.push_back(0);
  offsets.push_back(6);
  offsets.push_back((uint32_t)raw.size());

  mobi_record_decode::MobiRecord0Header header;
  header.compression = 2;
  header.text_len = 4;
  header.text_rec_count = 1;

  std::string merged;
  Expect(MergeAll(raw, offsets, header, &merged),
         "MergeSession PalmDOC should succeed");
  ExpectEq("PalmDOC decode", merged, " ABC");
}

void TestMergedTextWithHuffCdic() {
  const uint32_t off1 = 16;
  const uint32_t off2 = off1 + 256 * 4;

  std::string huff((size_t)off2 + 32 * 8, '\0');
  memcpy(&huff[0], "HUFF", 4);
  WriteBE32(&huff, 8, off1);
  WriteBE32(&huff, 12, off2);
  const uint32_t quick = 0x80u | 1u;
  for (size_t i = 0; i < 256; i++)
    WriteBE32(&huff, (size_t)off1 + i * 4, quick);

  std::string cdic(16, '\0');
  memcpy(&cdic[0], "CDIC", 4);
  WriteBE32(&cdic, 4, 16);
  WriteBE32(&cdic, 8, 1);
  WriteBE32(&cdic, 12, 1);
  cdic.push_back(0);
  cdic.push_back(2);
  cdic.push_back((char)0x80);
  cdic.push_back(1);
  cdic.push_back('A');

  std::string raw = "HEADER";
  raw.push_back('\0');
  std::vector<uint32_t> offsets;
  offsets.push_back(0);
  offsets.push_back(6);
  offsets.push_back(7);
  raw += huff;
  offsets.push_back((uint32_t)raw.size());
  raw += cdic;
  offsets.push_back((uint32_t)raw.size());

  mobi_record_decode::MobiRecord0Header header;
  header.compression = 17480;
  header.text_len = 8;
  header.text_rec_count = 1;
  header.huffcdic_record_index = 2;
  header.num_huffcdic_records = 2;

  std::string merged;
  Expect(MergeAll(raw, offsets, header, &merged),
         "MergeSession HUFF/CDIC should succeed");
  ExpectEq("HUFF/CDIC decode", merged, "AAAAAAAA");
}

void TestParseRecord0HeaderReadsEncryptionAndVersion() {
  std::string rec0(248, '\0');
  WriteBE16(&rec0, 0, 2);
  WriteBE16(&rec0, 12, 2);
  memcpy(&rec0[16], "MOBI", 4);
  WriteBE32(&rec0, 20, 232);
  WriteBE32(&rec0, 36, 8);
  mobi_record_decode::MobiRecord0Header header;
  Expect(mobi_record_decode::ParseRecord0Header((const uint8_t *)rec0.data(),
                                                rec0.size(), &header),
         "ParseRecord0Header should succeed");
  ExpectEqU32("encryption", header.encryption, 2);
  ExpectEqU32("file_version", header.file_version, 8);

  // PalmDOC without a MOBI header still reports the PalmDOC encryption field.
  std::string palm(16, '\0');
  WriteBE16(&palm, 12, 1);
  Expect(mobi_record_decode::ParseRecord0Header((const uint8_t *)palm.data(),
                                                palm.size(), &header),
         "ParseRecord0Header PalmDOC should succeed");
  ExpectEqU32("palmdoc encryption", header.encryption, 1);
  ExpectEqU32("palmdoc file_version", header.file_version, 0);
}

// Every byte past the fixed PalmDOC header is hostile; only "MOBI", the
// declared length and the text encoding are set on top.
std::string HostileRecord0(uint32_t header_len, size_t rec0_len) {
  std::string rec0(512, '\x11');
  memcpy(&rec0[16], "MOBI", 4);
  WriteBE32(&rec0, 20, header_len);
  rec0.resize(rec0_len);
  return rec0;
}

mobi_record_decode::MobiRecord0Header Parse(const std::string &rec0) {
  mobi_record_decode::MobiRecord0Header header;
  Expect(mobi_record_decode::ParseRecord0Header((const uint8_t *)rec0.data(),
                                                rec0.size(), &header),
         "ParseRecord0Header should succeed");
  return header;
}

// A field is read only when it ends inside the declared header and the record.
void TestParseRecord0HeaderStopsAtDeclaredHeader() {
  const uint32_t kHostile = 0x11111111u;
  const uint32_t kNull = mobi_record_decode::kNullIndex;
  struct Field {
    const char *name;
    size_t end; // rec0 offset just past the field
    uint32_t mobi_record_decode::MobiRecord0Header::*member;
    uint32_t none;
  };
  typedef mobi_record_decode::MobiRecord0Header H;
  const Field fields[] = {
      {"encoding", 32, &H::encoding, 1252},
      {"file_version", 40, &H::file_version, 0},
      {"title_offset", 88, &H::title_offset, 0},
      {"title_length", 92, &H::title_length, 0},
      {"first image", 112, &H::resource_start, 0},
      {"huffcdic index", 116, &H::huffcdic_record_index, 0},
      {"huffcdic count", 120, &H::num_huffcdic_records, 0},
      {"extra data flags", 244, &H::trailing_flags, 0},
      {"NCX index", 248, &H::indx_index, kNull},
  };
  for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
    const Field &f = fields[i];
    const std::string name(f.name);
    const uint32_t fits = (uint32_t)(f.end - 16);
    ExpectEqU32(name + " inside header", Parse(HostileRecord0(fits, 512)).*f.member,
                kHostile);
    ExpectEqU32(name + " past header",
                Parse(HostileRecord0(fits - 1, 512)).*f.member, f.none);
    ExpectEqU32(name + " past record",
                Parse(HostileRecord0(0xFFFFFFFFu, f.end - 1)).*f.member,
                f.none);
  }
}

void TestParseRecord0HeaderKf8IndicesNeedDeclaredHeader() {
  std::string rec0 = HostileRecord0(0, 264);
  WriteBE32(&rec0, 36, 8);
  const uint32_t kHostile = 0x11111111u;
  const uint32_t kNull = mobi_record_decode::kNullIndex;
  WriteBE32(&rec0, 20, 240); // ends at 256, after the skeleton index
  mobi_record_decode::MobiRecord0Header h = Parse(rec0);
  ExpectEqU32("fdst index", h.fdst_index, kHostile);
  ExpectEqU32("fdst count", h.fdst_count, kHostile);
  ExpectEqU32("frag index", h.frag_index, kHostile);
  ExpectEqU32("skel index", h.skel_index, kHostile);
  WriteBE32(&rec0, 20, 184); // ends at 200, after the FDST count
  h = Parse(rec0);
  ExpectEqU32("short: fdst count", h.fdst_count, kHostile);
  ExpectEqU32("short: frag index", h.frag_index, kNull);
  ExpectEqU32("short: skel index", h.skel_index, kNull);
  WriteBE32(&rec0, 20, 176);
  h = Parse(rec0);
  ExpectEqU32("shorter: fdst index", h.fdst_index, kNull);
  ExpectEqU32("shorter: fdst count", h.fdst_count, 0);
}

} // namespace

int main() {
  TestParseRecord0HeaderReadsEncryptionAndVersion();
  TestParseRecord0HeaderUsesWholeRecordOffsets();
  TestParseRecord0HeaderStopsAtDeclaredHeader();
  TestParseRecord0HeaderKf8IndicesNeedDeclaredHeader();
  TestTrailingEntryHelpers();
  TestMergedTextWithTrailingFlags();
  TestMergedTextWithPalmDoc();
  TestMergedTextWithHuffCdic();
  return 0;
}
