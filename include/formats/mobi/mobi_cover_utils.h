#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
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

// Reads the 32-bit header field at `offset` from the start of record 0 (the
// 16-byte PalmDOC header precedes the "MOBI" header). False, leaving *value
// alone, unless the field ends inside both the declared header and the record:
// past a short header lie EXTH or the title.
inline bool ReadHeaderField(const uint8_t *rec0, size_t rec0_len,
                            size_t offset, uint32_t *value) {
  if (!rec0 || rec0_len < 24 || memcmp(rec0 + 16, "MOBI", 4) != 0 ||
      offset < 16 || offset + 4 > rec0_len ||
      offset + 4 - 16 > ReadBE32(rec0 + 20))
    return false;
  *value = ReadBE32(rec0 + offset);
  return true;
}

// Reads first_non_book_index (rec0+0x50), first_image_index (rec0+0x6C) and the
// EXTH flags (rec0+0x80). Outputs are set to 0xFFFFFFFF when the field is
// unavailable. Returns true when a MOBI header was found. Any output pointer
// may be NULL.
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
  if (!rec0 || rec0_len < 24 || memcmp(rec0 + 16, "MOBI", 4) != 0)
    return false;
  if (first_non_book)
    ReadHeaderField(rec0, rec0_len, 0x50, first_non_book);
  if (first_image)
    ReadHeaderField(rec0, rec0_len, 0x6C, first_image);
  if (exth_flags)
    ReadHeaderField(rec0, rec0_len, 0x80, exth_flags);
  return true;
}

} // namespace mobi_cover_utils
