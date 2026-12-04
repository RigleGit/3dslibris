#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace mobi_record_decode {

constexpr uint32_t kNullIndex = 0xFFFFFFFFu;

struct MobiRecord0Header {
  uint16_t compression;
  // PalmDOC encryption type: 0 none, 1 legacy Mobipocket, 2 Mobipocket DRM.
  uint16_t encryption;
  uint32_t text_len;
  uint32_t text_rec_count;
  uint32_t encoding;
  uint32_t resource_start;
  uint32_t title_offset;
  uint32_t title_length;
  uint32_t huffcdic_record_index;
  uint32_t num_huffcdic_records;
  uint32_t trailing_flags;
  uint32_t indx_index;
  // MOBI header file version (6 = MOBI7/combo, 8 = KF8-only); 0 if absent.
  uint32_t file_version;
  // KF8 index records (calibre BookHeader: fdst 0xC0/0xC4, fragment table
  // 0xF8, skeleton table 0xFC); kNullIndex / 0 when the header has none.
  uint32_t fdst_index;
  uint32_t fdst_count;
  uint32_t frag_index;
  uint32_t skel_index;

  MobiRecord0Header();
};

bool ParseRecord0Header(const uint8_t *rec0, size_t rec0_len,
                        MobiRecord0Header *out);

size_t CountBitsSet(uint32_t x);
uint32_t GetVarLenFromEnd(const uint8_t *data, size_t len);
std::string RemoveTrailingEntries(const uint8_t *data, size_t len,
                                  uint32_t trailing_flags);

class MergeSession {
public:
  MergeSession();
  ~MergeSession();
  bool Begin(const std::string *raw, const std::vector<uint32_t> *offsets,
             const MobiRecord0Header &header, std::string *merged);
  int Step(); // 1 pending, 0 complete, -1 invalid, -2 out of memory
  unsigned Progress() const;
private:
  struct State;
  State *state_;
  MergeSession(const MergeSession &);
  MergeSession &operator=(const MergeSession &);
};

// Decodes one text record at a time (trailing entries removed, then stored,
// PalmDOC or HUFF/CDIC), as MergeSession does for each record. For HUFF/CDIC
// the records raw/offsets expose must include the HUFF and CDIC records.
class TextRecordDecoder {
public:
  TextRecordDecoder();
  ~TextRecordDecoder();
  bool Begin(const std::string &raw, const std::vector<uint32_t> &offsets,
             const MobiRecord0Header &header);
  bool Decode(const uint8_t *data, size_t len, std::string *out);
private:
  struct State;
  State *state_;
  TextRecordDecoder(const TextRecordDecoder &);
  TextRecordDecoder &operator=(const TextRecordDecoder &);
};

bool BuildMergedText(const std::string &raw, const std::vector<uint32_t> &offsets,
                     const MobiRecord0Header &header, std::string *merged);

} // namespace mobi_record_decode
