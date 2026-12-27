#include "shared/path_utils.h"
#include "formats/common/page_cache_utils.h"

#include "formats/common/binary_io_utils.h"
#include "shared/string_utils.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

namespace page_cache_utils {

PageCacheLayoutParams BuildLayoutParams(
    const char *book_path, int pixel_size, int line_spacing,
    int paragraph_spacing, int paragraph_indent, int orientation,
    int margin_left, int margin_right, int margin_top, int margin_bottom,
    const char *regular_font) {
  PageCacheLayoutParams params;
  if (!book_path)
    return params;
  struct stat st;
  if (paths::StatWithMtime(book_path, &st)) {
    params.file_size = (long long)st.st_size;
    params.file_mtime = (long long)st.st_mtime;
  }
  params.pixel_size = pixel_size;
  params.line_spacing = line_spacing;
  params.paragraph_spacing = paragraph_spacing;
  params.paragraph_indent = paragraph_indent;
  params.orientation = orientation;
  params.margin_left = margin_left;
  params.margin_right = margin_right;
  params.margin_top = margin_top;
  params.margin_bottom = margin_bottom;
  params.regular_font = regular_font ? regular_font : "";
  return params;
}

std::string CompositionVariantToken(const std::string &hyphenation_pattern) {
  static const char kCompositionVersion = 'B';
  std::string token = std::string(":c") + kCompositionVersion;
  token += hyphenation_pattern.empty() ? std::string(":hy0")
                                       : ":hy-" + hyphenation_pattern;
  return token;
}

std::string BuildPageCachePath(const std::string &cache_dir,
                               const std::string &extension,
                               const std::string &book_path,
                               const PageCacheLayoutParams &params) {
  if (cache_dir.empty() || extension.empty() || book_path.empty())
    return std::string();

  std::string key = "src2|" + book_path;
  key.push_back('|');
  key += std::to_string(params.file_size);
  key.push_back('|');
  key += std::to_string(params.file_mtime);
  key.push_back('|');
  key += std::to_string(params.pixel_size);
  key.push_back('|');
  key += std::to_string(params.line_spacing);
  key.push_back('|');
  key += std::to_string(params.paragraph_spacing);
  key.push_back('|');
  key += std::to_string(params.paragraph_indent);
  key.push_back('|');
  key += std::to_string(params.orientation);
  key.push_back('|');
  key += std::to_string(params.margin_left);
  key.push_back('|');
  key += std::to_string(params.margin_right);
  key.push_back('|');
  key += std::to_string(params.margin_top);
  key.push_back('|');
  key += std::to_string(params.margin_bottom);
  key.push_back('|');
  key += params.regular_font;
  if (!params.variant_token.empty()) {
    key.push_back('|');
    key += params.variant_token;
  }

  uint64_t hash = Fnv1a64(key);
  char out[192];
  snprintf(out, sizeof(out), "%s/%016llx%s", cache_dir.c_str(),
           (unsigned long long)hash, extension.c_str());
  return std::string(out);
}

bool ReadRawString(FILE *fp, size_t length, std::string *out) {
  if (!out)
    return false;
  out->clear();
  if (length == 0)
    return true;
  out->resize(length);
  return binary_io_utils::ReadRaw(fp, &(*out)[0], length);
}

bool ReadLengthPrefixedString16(FILE *fp, uint16_t max_bytes, bool allow_empty,
                                std::string *out) {
  if (!fp || !out)
    return false;

  uint16_t length = 0;
  if (!binary_io_utils::ReadRaw(fp, &length, sizeof(length)) ||
      length > max_bytes || (!allow_empty && length == 0)) {
    return false;
  }
  return ReadRawString(fp, length, out);
}

// ---------- Cursor-based (memory buffer) variants ----------
//
// Eliminate the stdio overhead that dominates cache-hit time on large
// EPUBs: walk a pre-fetched buffer with bounds-checked pointer reads.

bool ReadRawString(BufReader *r, size_t length, std::string *out) {
  if (!r || !out)
    return false;
  out->clear();
  if (length == 0)
    return true;
  if (!r->Remaining(length))
    return false;
  out->assign((const char *)r->cur, length);
  r->cur += length;
  return true;
}

} // namespace page_cache_utils
