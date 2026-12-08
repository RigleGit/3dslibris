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
// justification stretch cap, widow/orphan control): bump N whenever those
// rules change pagination so older caches are never reused. "hy0" means no pattern hyphenation (pref off
// or language unsupported); otherwise the pattern name selects the language.
std::string CompositionVariantToken(const std::string &hyphenation_pattern);

typedef std::vector<uint32_t> CachedPage;

struct CachedChapter {
  uint16_t page;
  uint8_t level;
  std::string title;

  CachedChapter();
  CachedChapter(uint16_t page, uint8_t level, const std::string &title);
};

std::string BuildPageCachePath(const std::string &cache_dir,
                               const std::string &extension,
                               const std::string &book_path,
                               const PageCacheLayoutParams &params);

std::string ClampString(const std::string &value, size_t max_bytes);
bool WriteRawString(FILE *fp, const std::string &value);
bool ReadRawString(FILE *fp, size_t length, std::string *out);

bool WriteLengthPrefixedString16(FILE *fp, const std::string &value,
                                 uint16_t max_bytes, bool allow_empty = true,
                                 uint16_t *written_length = NULL);
bool ReadLengthPrefixedString16(FILE *fp, uint16_t max_bytes, bool allow_empty,
                                std::string *out);

bool WriteChapters(FILE *fp, const std::vector<CachedChapter> &chapters,
                   uint16_t max_title_bytes);
bool ReadChapters(FILE *fp, uint32_t count, uint16_t max_title_bytes,
                  std::vector<CachedChapter> *chapters);

// Cursor-based variants. Same wire format as the FILE* path above; reading
// from a pre-fetched memory buffer avoids the per-record stdio overhead that
// dominates cache-hit time on large EPUBs (~1.3ms per page via fread()).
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
bool ReadLengthPrefixedString16(BufReader *r, uint16_t max_bytes,
                                bool allow_empty, std::string *out);
bool ReadPages(BufReader *r, uint32_t count, uint16_t max_page_codepoints,
               std::vector<CachedPage> *pages);
bool ReadChapters(BufReader *r, uint32_t count, uint16_t max_title_bytes,
                  std::vector<CachedChapter> *chapters);

// Buffer-writing analog of BufReader. Used by the page-cache save path to
// build the body section in memory before deflating with zlib.
struct BufWriter {
  std::vector<uint8_t> *out;

  explicit BufWriter(std::vector<uint8_t> *target) : out(target) {}

  bool WriteRaw(const void *src, size_t n) {
    if (!out)
      return false;
    if (n) {
      const uint8_t *p = (const uint8_t *)src;
      out->insert(out->end(), p, p + n);
    }
    return true;
  }
};

bool WriteRawString(BufWriter *w, const std::string &value);
bool WriteLengthPrefixedString16(BufWriter *w, const std::string &value,
                                 uint16_t max_bytes, bool allow_empty = true,
                                 uint16_t *written_length = NULL);
bool WritePages(BufWriter *w, const std::vector<CachedPage> &pages,
                uint16_t max_page_codepoints);
bool WriteChapters(BufWriter *w, const std::vector<CachedChapter> &chapters,
                   uint16_t max_title_bytes);

// zlib helpers. Compress an in-memory body into `compressed` (deflated
// payload only; caller writes lengths to disk). Decompress inflates a
// known-uncompressed-size payload from a buffer.
bool CompressBody(const std::vector<uint8_t> &body,
                  std::vector<uint8_t> *compressed);
bool DecompressBody(const uint8_t *compressed_data, size_t compressed_size,
                    size_t uncompressed_size, std::vector<uint8_t> *out);

} // namespace page_cache_utils
