/*
    3dslibris - mobi_parser_core.h

    Core MOBI parser helpers shared by format dispatch.
*/

#pragma once

#include <3ds/types.h>

#include <string>
#include <vector>

namespace mobi_parser_core {

struct MobiHeaderInfo {
  u16 compression;
  u32 text_len;
  u32 text_rec_count;
  u32 encoding;
  u32 first_non_book_index;
  u32 mobi_full_name_off;
  u32 mobi_full_name_len;
  u32 huffcdic_record_index;
  u32 num_huffcdic_records;
  u32 trailing_flags;
  u32 ncx_index;
  // KF8-only book (record 0 has file version 8): the text is SKEL/FRAG flows
  // rebuilt by mobi_kf8. The indexes are record numbers.
  bool kf8;
  u32 kf8_skel_index;
  u32 kf8_frag_index;
  u32 kf8_fdst_index;
  u32 kf8_fdst_count;
  std::vector<u32> offsets;

  MobiHeaderInfo();
};

u8 LoadMobiSource(const char *path, std::string *raw, u64 *t_after_read,
                  size_t max_bytes);

u8 ParseMobiHeader(const std::string &raw, MobiHeaderInfo *header);

// Record 0 half of ParseMobiHeader. header->offsets must already hold the
// record table of the same file; rec0 is the record 0 payload.
u8 ParseMobiHeaderRecord0(const u8 *rec0, size_t rec0_len,
                          MobiHeaderInfo *header);

bool BuildMobiMergedText(const std::string &raw, const MobiHeaderInfo &header,
                         std::string *merged);

bool IsSupportedCompression(u16 compression);

} // namespace mobi_parser_core
