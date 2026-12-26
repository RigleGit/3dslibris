#pragma once
#include "formats/common/book_meta_cache.h"
#include "shared/book_ext_utils.h"

namespace library_metadata {
enum class Status {Ready, Unsupported, Error, Cancelled, NeedsPreparation};
struct Value {
  book_meta_cache::MetaEntry entry;
  bool extracted=false, cache_saved=true;
};
typedef bool (*Cancelled)(void *);
// True for the formats Prepare can read or cache. Cheap and extension-only:
// it never touches the file. Prepare uses it for its Unsupported check.
inline bool CanReadCachedMetadata(const char *path) {
  return HasExtCI(path, ".epub") || book_ext_utils::IsFb2Family(path) ||
         book_ext_utils::IsMobiFamily(path) || HasExtCI(path, ".cbz") ||
         HasExtCI(path, ".xps") || HasExtCI(path, ".oxps") ||
         HasExtCI(path, ".pdf") || book_ext_utils::IsDocx(path);
}
// Metadata only. Never creates Book/pages, decodes images or polls APT/input.
// A successful result certifies both fields, including an absent (empty) field.
// cache_only returns NeedsPreparation on a miss, without reading book content.
Status Prepare(const std::string &path, Value *out,
               Cancelled cancelled=nullptr, void *context=nullptr, bool cache_only=false);
// Title, authors and language from a MOBI record 0. False when it is damaged.
bool ReadMobiRecord0(const unsigned char *record, size_t size,
                     book_meta_cache::MetaEntry *out);
Status ReadMuPdf(const std::string &path, book_meta_cache::MetaEntry *out);
}
