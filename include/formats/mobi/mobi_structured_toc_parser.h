/*
    3dslibris - mobi_structured_toc_parser.h

    Structured TOC parser for MOBI INDX/TAGX/CNCX records.
*/

#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include <3ds/types.h>

class IStatusReporter;

namespace mobi_structured_toc_parser {

static const u32 kMobiNullIndex = 0xFFFFFFFFu;

struct MobiStructuredTocEntry {
  std::string title;
  u32 pos; // Raw MOBI filepos offset in merged text stream.
  u8 level;
};

struct ParseCallbacks {
  std::string (*decode_bytes_to_utf8)(const std::string &in, u32 encoding);
  std::string (*normalize_title)(const std::string &in);
  bool (*reject_title)(const std::string &in);
};

// KF8 NCX entries locate their target as (fragment id, offset) in tag 6
// instead of a byte offset in tag 1. With a resolver the entry position is
// resolve(fid, off); an unresolvable pair leaves the position null.
struct PositionResolver {
  bool (*resolve)(const void *context, u32 fid, u32 off, u32 *pos);
  const void *context;
  PositionResolver() : resolve(NULL), context(NULL) {}
};

bool ParseStructuredToc(const std::string &raw, const std::vector<u32> &offsets,
                        u32 ncx_index, u32 encoding,
                        const ParseCallbacks &callbacks,
                        std::vector<MobiStructuredTocEntry> *out,
                        IStatusReporter *reporter,
                        const PositionResolver *kf8_resolver = NULL);

// Tag values of one INDX entry, keyed by tag number.
typedef std::unordered_map<u8, std::vector<u32> > TagMap;

struct IndexEntry {
  std::string ident; // entry text as stored (bytes, not decoded)
  TagMap tags;
};

// Reads every entry of the index whose main INDX record is index_record (the
// SKEL and FRAG indexes of a KF8 book use the same layout as the NCX). Strict:
// false on any malformed record or entry. CNCX strings are not read.
bool ReadIndex(const std::string &raw, const std::vector<u32> &offsets,
               u32 index_record, std::vector<IndexEntry> *out);

// Highest record index ParseStructuredToc reads for this NCX main record: the
// INDX records and the CNCX records that follow it. False when the record is
// not a usable index (the parse would fail too).
bool NcxLastRecord(const std::string &main_record, u32 ncx_index,
                   size_t record_count, u32 *last_record);

} // namespace mobi_structured_toc_parser

