#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mobi_cover_utils {

inline uint16_t ReadBE16(const uint8_t *p) {
  return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

inline uint32_t ReadBE32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

inline bool ParsePdbRecordOffsets(const uint8_t *data, size_t size,
                                  uint32_t file_size,
                                  std::vector<uint32_t> *offsets) {
  if (!data || !offsets || size < 78)
    return false;

  const uint16_t rec_count = ReadBE16(data + 76);
  if (rec_count == 0 || size < 78 + (size_t)rec_count * 8)
    return false;

  offsets->assign((size_t)rec_count + 1, 0);
  for (uint16_t i = 0; i < rec_count; i++) {
    const uint32_t off = ReadBE32(data + 78 + (size_t)i * 8);
    if (off >= file_size)
      return false;
    if (i > 0 && off < (*offsets)[(size_t)i - 1])
      return false;
    (*offsets)[(size_t)i] = off;
  }
  (*offsets)[(size_t)rec_count] = file_size;
  return true;
}

inline bool ParsePdbRecordOffsets(const uint8_t *data, size_t size,
                                  std::vector<uint32_t> *offsets) {
  return ParsePdbRecordOffsets(data, size, (uint32_t)size, offsets);
}

inline size_t PdbOffsetTableSizeFromHeader(const uint8_t *data, size_t size) {
  if (!data || size < 78)
    return 0;
  const uint16_t rec_count = ReadBE16(data + 76);
  if (rec_count == 0)
    return 0;
  return 78 + (size_t)rec_count * 8;
}

// Reads first_non_book_index (rec0+0x50), first_image_index (rec0+0x6C) and the
// EXTH flags (rec0+0x80) from record 0. Offsets are measured from the start of
// record 0 (the 16-byte PalmDOC header precedes the "MOBI" header at +16).
// Outputs are set to 0xFFFFFFFF when the field is unavailable (missing MOBI
// header, header too short, or record truncated). Returns true when a valid
// MOBI header was found. Any output pointer may be NULL.
inline bool ParseMobiHeaderIndices(const uint8_t *rec0, size_t rec0_len,
                                   uint32_t *first_non_book,
                                   uint32_t *first_image,
                                   uint32_t *exth_flags) {
  if (first_non_book)
    *first_non_book = 0xFFFFFFFFu;
  if (first_image)
    *first_image = 0xFFFFFFFFu;
  if (exth_flags)
    *exth_flags = 0xFFFFFFFFu;
  if (!rec0 || rec0_len < 24 || rec0[16] != 'M' || rec0[17] != 'O' ||
      rec0[18] != 'B' || rec0[19] != 'I')
    return false;
  const uint32_t mobi_len = ReadBE32(rec0 + 20);
  const size_t avail = rec0_len;
  if (first_non_book && (size_t)mobi_len + 16 >= 0x54 && avail >= 0x54)
    *first_non_book = ReadBE32(rec0 + 0x50);
  if (first_image && (size_t)mobi_len + 16 >= 0x70 && avail >= 0x70)
    *first_image = ReadBE32(rec0 + 0x6C);
  if (exth_flags && (size_t)mobi_len + 16 >= 0x84 && avail >= 0x84)
    *exth_flags = ReadBE32(rec0 + 0x80);
  return true;
}

} // namespace mobi_cover_utils
