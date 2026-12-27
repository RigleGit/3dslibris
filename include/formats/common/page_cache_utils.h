#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

namespace page_cache_utils {

struct PageCacheLayoutParams {
  long long file_size;
  long long file_mtime;
  int pixel_size;
  int line_spacing;
  int paragraph_spacing;
  int paragraph_indent;
  int orientation;
  int margin_left;
  int margin_right;
  int margin_top;
  int margin_bottom;
  std::string regular_font;
  std::string variant_token;

  PageCacheLayoutParams()
      : file_size(0), file_mtime(0), pixel_size(0), line_spacing(0),
        paragraph_spacing(0), paragraph_indent(0), orientation(0),
        margin_left(0), margin_right(0), margin_top(0), margin_bottom(0) {}
};

// Capture the Book's effective layout and source-file identity. Each format
// adds its own variant token before building the persistent path.
PageCacheLayoutParams BuildLayoutParams(
    const char *book_path, int pixel_size, int line_spacing,
    int paragraph_spacing, int paragraph_indent, int orientation,
    int margin_left, int margin_right, int margin_top, int margin_bottom,
    const char *regular_font);

// Page-composition part of the layout key, shared by every reflowable format.
// "c<N>" is the composition rules version (line breaking, hyphenation,
// publisher margin cap, widow/orphan control): bump N whenever those
// rules change pagination so older caches are never reused. "hy0" means no
// pattern hyphenation; see Book::GetHyphenationPatternName for the other names.
std::string CompositionVariantToken(const std::string &hyphenation_pattern);

std::string BuildPageCachePath(const std::string &cache_dir,
                               const std::string &extension,
                               const std::string &book_path,
                               const PageCacheLayoutParams &params);

bool ReadRawString(FILE *fp, size_t length, std::string *out);

bool ReadLengthPrefixedString16(FILE *fp, uint16_t max_bytes, bool allow_empty,
                                std::string *out);

// Reading from a pre-fetched memory buffer avoids the per-record stdio overhead
// that dominates cache-hit time on large EPUBs (~1.3ms per page via fread()).
struct BufReader {
  const uint8_t *cur;
  const uint8_t *end;

  BufReader(const uint8_t *data, size_t size)
      : cur(data), end(data + size) {}

  bool Remaining(size_t n) const {
    return (size_t)(end - cur) >= n;
  }
  bool ReadRaw(void *dst, size_t n) {
    if (!Remaining(n))
      return false;
    if (n)
      memcpy(dst, cur, n);
    cur += n;
    return true;
  }
};

bool ReadRawString(BufReader *r, size_t length, std::string *out);

} // namespace page_cache_utils
