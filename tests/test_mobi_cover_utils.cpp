#include "formats/mobi/mobi_cover_utils.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

[[noreturn]] void Fail(const char *msg) {
  std::fprintf(stderr, "%s\n", msg);
  std::exit(1);
}

void WriteBE16(std::vector<uint8_t> *buf, size_t off, uint16_t value) {
  (*buf)[off + 0] = (uint8_t)((value >> 8) & 0xFF);
  (*buf)[off + 1] = (uint8_t)(value & 0xFF);
}

void WriteBE32(std::vector<uint8_t> *buf, size_t off, uint32_t value) {
  (*buf)[off + 0] = (uint8_t)((value >> 24) & 0xFF);
  (*buf)[off + 1] = (uint8_t)((value >> 16) & 0xFF);
  (*buf)[off + 2] = (uint8_t)((value >> 8) & 0xFF);
  (*buf)[off + 3] = (uint8_t)(value & 0xFF);
}

void TestOffsetTableSizeUsesRecordCount() {
  std::vector<uint8_t> header(94, 0);
  WriteBE16(&header, 76, 2);
  const size_t size =
      mobi_cover_utils::PdbOffsetTableSizeFromHeader(header.data(), header.size());
  if (size != 94)
    Fail("pdb offset table size should include all record entries");
}

void TestParseOffsetsUsesFileSizeForSentinel() {
  std::vector<uint8_t> header(94, 0);
  WriteBE16(&header, 76, 2);
  WriteBE32(&header, 78, 120);
  WriteBE32(&header, 86, 640);

  std::vector<uint32_t> offsets;
  if (!mobi_cover_utils::ParsePdbRecordOffsets(header.data(), header.size(),
                                               1000, &offsets)) {
    Fail("offset table should parse with external file size");
  }
  if (offsets.size() != 3 || offsets[0] != 120 || offsets[1] != 640 ||
      offsets[2] != 1000) {
    Fail("parsed offsets should preserve records and final file sentinel");
  }
}

void TestParseOffsetsRejectsOutOfFileBounds() {
  std::vector<uint8_t> header(94, 0);
  WriteBE16(&header, 76, 2);
  WriteBE32(&header, 78, 120);
  WriteBE32(&header, 86, 1200);

  std::vector<uint32_t> offsets;
  if (mobi_cover_utils::ParsePdbRecordOffsets(header.data(), header.size(),
                                              1000, &offsets)) {
    Fail("offset parser should reject records beyond file bounds");
  }
}

std::vector<uint8_t> MakeRec0(size_t len, uint32_t mobi_len) {
  std::vector<uint8_t> rec(len, 0);
  if (len >= 20) {
    rec[16] = 'M'; rec[17] = 'O'; rec[18] = 'B'; rec[19] = 'I';
  }
  if (len >= 24)
    WriteBE32(&rec, 20, mobi_len);
  return rec;
}

void TestHeaderIndicesUseRecordRelativeOffsets() {
  std::vector<uint8_t> rec = MakeRec0(248, 232);
  WriteBE32(&rec, 0x50, 7);
  WriteBE32(&rec, 0x6C, 9);
  WriteBE32(&rec, 0x80, 0x40);
  // Decoys at the previously (wrongly) read MOBI-relative locations.
  WriteBE32(&rec, 16 + 0x6C, 1111);
  WriteBE32(&rec, 16 + 0x80, 2222);
  uint32_t nb = 0, fi = 0, ef = 0;
  if (!mobi_cover_utils::ParseMobiHeaderIndices(rec.data(), rec.size(), &nb,
                                                &fi, &ef))
    Fail("valid MOBI header should parse");
  if (nb != 7) Fail("first_non_book should come from rec0+0x50");
  if (fi != 9) Fail("first_image should come from rec0+0x6C");
  if (ef != 0x40) Fail("exth flags should come from rec0+0x80");
}

void TestHeaderIndicesNoImagesSentinel() {
  std::vector<uint8_t> rec = MakeRec0(248, 232);
  WriteBE32(&rec, 0x6C, 0xFFFFFFFFu);
  uint32_t nb = 0, fi = 0, ef = 0;
  mobi_cover_utils::ParseMobiHeaderIndices(rec.data(), rec.size(), &nb, &fi,
                                           &ef);
  if (fi != 0xFFFFFFFFu) Fail("no-image sentinel should be preserved");
}

void TestHeaderIndicesTruncatedRecord() {
  std::vector<uint8_t> rec = MakeRec0(0x78, 232);
  WriteBE32(&rec, 0x50, 7);
  WriteBE32(&rec, 0x6C, 9);
  uint32_t nb = 0, fi = 0, ef = 0;
  if (!mobi_cover_utils::ParseMobiHeaderIndices(rec.data(), rec.size(), &nb,
                                                &fi, &ef))
    Fail("truncated record with MOBI magic should still report header");
  if (nb != 7 || fi != 9) Fail("available fields should still parse");
  if (ef != 0xFFFFFFFFu) Fail("truncated exth flags should be unavailable");

  rec = MakeRec0(0x60, 232);
  mobi_cover_utils::ParseMobiHeaderIndices(rec.data(), rec.size(), &nb, &fi,
                                           &ef);
  if (nb == 0xFFFFFFFFu) Fail("first_non_book fits in 0x60 bytes");
  if (fi != 0xFFFFFFFFu || ef != 0xFFFFFFFFu)
    Fail("fields beyond rec0_len must be unavailable");
}

void TestHeaderIndicesShortMobiHeaderAndNoMagic() {
  std::vector<uint8_t> rec = MakeRec0(248, 0x30);  // header ends at 0x40
  WriteBE32(&rec, 0x6C, 9);
  uint32_t nb = 0, fi = 0, ef = 0;
  mobi_cover_utils::ParseMobiHeaderIndices(rec.data(), rec.size(), &nb, &fi,
                                           &ef);
  if (fi != 0xFFFFFFFFu || nb != 0xFFFFFFFFu || ef != 0xFFFFFFFFu)
    Fail("fields beyond declared MOBI length must be unavailable");

  rec = MakeRec0(248, 232);
  rec[16] = 'X';
  if (mobi_cover_utils::ParseMobiHeaderIndices(rec.data(), rec.size(), &nb,
                                               &fi, &ef))
    Fail("missing MOBI magic should fail");
  if (fi != 0xFFFFFFFFu) Fail("outputs must be sentinel on failure");
  if (mobi_cover_utils::ParseMobiHeaderIndices(NULL, 0, &nb, &fi, &ef))
    Fail("null input should fail");
}

} // namespace

int main() {
  TestHeaderIndicesUseRecordRelativeOffsets();
  TestHeaderIndicesNoImagesSentinel();
  TestHeaderIndicesTruncatedRecord();
  TestHeaderIndicesShortMobiHeaderAndNoMagic();
  TestOffsetTableSizeUsesRecordCount();
  TestParseOffsetsUsesFileSizeForSentinel();
  TestParseOffsetsRejectsOutOfFileBounds();
  return 0;
}
