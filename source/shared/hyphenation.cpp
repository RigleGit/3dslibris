#include "shared/hyphenation.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "utf8proc.h"

namespace hyphenation {

namespace {

const uint32_t kSoftHyphen = 0x00AD;
const size_t kHeaderSize = 24;
const size_t kNodeSize = 8;

uint32_t RdU32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}
uint32_t RdU16(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

struct LanguageCode {
  const char *code;
  const char *pattern;
};

// ISO 639-1 codes plus their ISO 639-2 equivalents (French and German have two).
const LanguageCode kLanguageCodes[] = {
    {"en", "en-us"}, {"eng", "en-us"}, {"es", "es"},  {"spa", "es"},
    {"fr", "fr"},    {"fra", "fr"},    {"fre", "fr"}, {"de", "de"},
    {"deu", "de"},   {"ger", "de"},    {"it", "it"},  {"ita", "it"},
    {"pt", "pt"},    {"por", "pt"},    {"ca", "ca"},  {"cat", "ca"},
};

// Regions that follow British hyphenation. "uk" is not a valid region code, but
// books use it.
const char *const kBritishRegions[] = {"gb", "gbr", "uk", "au", "aus",
                                       "nz", "nzl", "ie", "irl", "za",
                                       "zaf", "in", "ind"};

bool IsBritishRegion(const std::string &region) {
  for (const char *british : kBritishRegions) {
    if (region == british) return true;
  }
  return false;
}

// Removes and returns the first '-' separated subtag.
std::string TakeSubtag(std::string *tag) {
  const size_t dash = tag->find('-');
  const std::string subtag = tag->substr(0, dash);
  tag->erase(0, dash == std::string::npos ? dash : dash + 1);
  return subtag;
}

} // namespace

const Pattern kPatterns[] = {
    {"en-us", "English US"}, {"en-gb", "English UK"}, {"es", "Spanish"},
    {"fr", "French"},        {"de", "German"},        {"it", "Italian"},
    {"pt", "Portuguese"},    {"ca", "Catalan"},
};
const size_t kPatternCount = sizeof(kPatterns) / sizeof(kPatterns[0]);

const char *const kOverrideOff = "off";

size_t FindPattern(const std::string &name) {
  size_t i = 0;
  while (i < kPatternCount && name != kPatterns[i].name) ++i;
  return i;
}

const char *PatternNameForLanguage(const char *language) {
  std::string tag = language ? language : "";
  for (char &c : tag) {
    if (c == '_') c = '-';
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
  }

  const std::string code = TakeSubtag(&tag);
  std::string region = TakeSubtag(&tag);
  if (region.size() == 4) region = TakeSubtag(&tag); // script, as in "en-Latn-GB"

  const bool english = code == "en" || code == "eng";
  if (english && IsBritishRegion(region)) return "en-gb";
  for (const LanguageCode &known : kLanguageCodes) {
    if (code == known.code) return known.pattern;
  }
  return nullptr;
}

bool PatternPath(const char *dir, const std::string &name, std::string *out) {
  if (name.empty() || !dir || !out) return false;
  *out = dir;
  if (!out->empty() && (*out)[out->size() - 1] != '/') *out += '/';
  *out += name;
  *out += ".hyb";
  return true;
}

bool ResolvePatternPath(const char *const *dirs, size_t count,
                        const std::string &name, PathExistsFn exists, void *ctx,
                        std::string *out) {
  if (!dirs || !exists || !out) return false;
  for (size_t i = 0; i < count; i++) {
    std::string candidate;
    if (!PatternPath(dirs[i], name, &candidate)) return false;
    if (exists(candidate.c_str(), ctx)) {
      *out = candidate;
      return true;
    }
  }
  return false;
}

Hyphenator::Hyphenator()
    : data_(nullptr), size_(0), left_min_(2), right_min_(3), alpha_count_(0),
      node_count_(0), exc_count_(0), alphabet_(nullptr), nodes_(nullptr),
      pool_(nullptr), exc_offsets_(nullptr), exc_data_(nullptr) {}

Hyphenator::~Hyphenator() { Unload(); }

void Hyphenator::Unload() {
  free(data_);
  data_ = nullptr;
  size_ = 0;
  alpha_count_ = node_count_ = exc_count_ = 0;
  alphabet_ = nodes_ = pool_ = exc_offsets_ = exc_data_ = nullptr;
}

bool Hyphenator::LoadFile(const char *path) {
  Unload();
  if (!path) return false;
  FILE *f = fopen(path, "rb");
  if (!f) return false;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return false;
  }
  long len = ftell(f);
  if (len < (long)kHeaderSize || len > (4L << 20) ||
      fseek(f, 0, SEEK_SET) != 0) {
    fclose(f);
    return false;
  }
  uint8_t *buf = (uint8_t *)malloc((size_t)len);
  if (!buf) {
    fclose(f);
    return false;
  }
  size_t got = fread(buf, 1, (size_t)len, f);
  fclose(f);
  if (got != (size_t)len) {
    free(buf);
    return false;
  }
  return Adopt(buf, (size_t)len);
}

bool Hyphenator::LoadMemory(const uint8_t *data, size_t size) {
  Unload();
  if (!data || size < kHeaderSize) return false;
  uint8_t *buf = (uint8_t *)malloc(size);
  if (!buf) return false;
  memcpy(buf, data, size);
  return Adopt(buf, size);
}

// Takes ownership of buf (freed on failure).
bool Hyphenator::Adopt(uint8_t *buf, size_t size) {
  if (size < kHeaderSize || memcmp(buf, "HYB1", 4) != 0) {
    free(buf);
    return false;
  }
  uint32_t alpha = RdU16(buf + 4);
  uint32_t nodes = RdU32(buf + 8);
  uint32_t pool = RdU32(buf + 12);
  uint32_t exc = RdU32(buf + 16);
  uint32_t exc_size = RdU32(buf + 20);
  uint64_t need = (uint64_t)kHeaderSize + (uint64_t)alpha * 4 +
                  (uint64_t)nodes * kNodeSize + pool + (uint64_t)exc * 4 +
                  exc_size;
  if (need != size || nodes == 0 || alpha == 0 || alpha > 254) {
    free(buf);
    return false;
  }
  // One validation pass: every later access in Hyphenate() is then in range.
  const uint8_t *nodes_p = buf + kHeaderSize + (size_t)alpha * 4;
  const uint8_t *pool_p = nodes_p + (size_t)nodes * kNodeSize;
  const uint8_t *exc_off_p = pool_p + pool;
  const uint8_t *exc_data_p = exc_off_p + (size_t)exc * 4;
  for (uint32_t i = 0; i < nodes; ++i) {
    const uint8_t *nd = nodes_p + (size_t)i * kNodeSize;
    uint32_t count = nd[1];
    if (count && (uint64_t)RdU32(nd + 4) + count > nodes) {
      free(buf);
      return false;
    }
    uint32_t voff = RdU16(nd + 2);
    if (voff) {
      if (voff >= pool || voff + 1u + pool_p[voff] > pool) {
        free(buf);
        return false;
      }
    }
  }
  for (uint32_t i = 0; i < exc; ++i) {
    uint32_t off = RdU32(exc_off_p + (size_t)i * 4);
    if (off >= exc_size) {
      free(buf);
      return false;
    }
    uint32_t len = exc_data_p[off];
    if ((uint64_t)off + 1 + len + ((len + 7) >> 3) > exc_size) {
      free(buf);
      return false;
    }
  }
  data_ = buf;
  size_ = size;
  alpha_count_ = alpha;
  node_count_ = nodes;
  exc_count_ = exc;
  alphabet_ = buf + kHeaderSize;
  nodes_ = alphabet_ + (size_t)alpha * 4;
  pool_ = nodes_ + (size_t)nodes * kNodeSize;
  exc_offsets_ = pool_ + pool;
  exc_data_ = exc_offsets_ + (size_t)exc * 4;
  return true;
}

int Hyphenator::LetterIndex(uint32_t cp) const {
  uint32_t lo = 0, hi = alpha_count_;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    uint32_t v = RdU32(alphabet_ + (size_t)mid * 4);
    if (v == cp) return (int)mid + 1;
    if (v < cp) lo = mid + 1;
    else hi = mid;
  }
  return -1;
}

bool Hyphenator::LookupException(const uint8_t *letters, size_t n,
                                 const uint8_t **mask) const {
  uint32_t lo = 0, hi = exc_count_;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    const uint8_t *e = exc_data_ + RdU32(exc_offsets_ + (size_t)mid * 4);
    size_t elen = e[0];
    size_t m = elen < n ? elen : n;
    int c = memcmp(e + 1, letters, m);
    if (c == 0) c = elen < n ? -1 : (elen > n ? 1 : 0);
    if (c == 0) {
      *mask = e + 1 + elen;
      return true;
    }
    if (c < 0) lo = mid + 1;
    else hi = mid;
  }
  return false;
}

bool Hyphenator::Hyphenate(const uint32_t *cps, size_t n,
                           uint8_t *breaks_out) const {
  if (!breaks_out) return false;
  if (n) memset(breaks_out, 0, n);
  if (!data_ || !cps || n < 2) return false;

  bool any = false;
  bool has_shy = false;
  for (size_t i = 0; i < n; ++i) {
    if (cps[i] == kSoftHyphen) {
      has_shy = true;
      break;
    }
  }
  if (has_shy) {
    for (size_t i = 0; i + 1 < n; ++i) {
      // A trailing soft hyphen is not a break inside the word.
      if (cps[i] == kSoftHyphen) {
        breaks_out[i] = 1;
        any = true;
      }
    }
    return any;
  }

  if (n > kMaxWordLength) return false;
  if (n < (size_t)left_min_ + right_min_) return false;

  // Padded word: '.' letters '.'
  uint8_t w[kMaxWordLength + 2];
  w[0] = 0;
  for (size_t i = 0; i < n; ++i) {
    uint32_t cp = cps[i];
    if (cp >= '0' && cp <= '9') return false;
    int32_t lc = utf8proc_tolower((utf8proc_int32_t)cp);
    int li = LetterIndex((uint32_t)lc);
    if (li < 0) return false;
    w[i + 1] = (uint8_t)li;
  }
  w[n + 1] = 0;

  // hv[p] = max pattern value before padded position p; a break after t
  // letters sits before padded position t + 1.
  uint8_t hv[kMaxWordLength + 3];
  memset(hv, 0, n + 3);

  const uint8_t *mask = nullptr;
  const bool is_exc = LookupException(w + 1, n, &mask);
  if (is_exc) {
    for (size_t t = 1; t < n; ++t) {
      if (mask[t >> 3] & (1u << (t & 7))) hv[t + 1] = 1;
    }
  } else {
    const size_t total = n + 2;
    for (size_t i = 0; i < total; ++i) {
      uint32_t node = 0; // root
      for (size_t j = i; j < total; ++j) {
        const uint8_t *nd = nodes_ + (size_t)node * kNodeSize;
        uint32_t count = nd[1];
        if (count == 0) break;
        uint32_t child0 = RdU32(nd + 4);
        uint32_t lo = 0, hi = count;
        uint8_t ch = w[j];
        bool found = false;
        while (lo < hi) {
          uint32_t mid = (lo + hi) / 2;
          uint8_t mc = nodes_[((size_t)child0 + mid) * kNodeSize];
          if (mc == ch) {
            node = child0 + mid;
            found = true;
            break;
          }
          if (mc < ch) lo = mid + 1;
          else hi = mid;
        }
        if (!found) break;
        uint32_t voff = RdU16(nodes_ + (size_t)node * kNodeSize + 2);
        if (voff) {
          const uint8_t *v = pool_ + voff;
          uint32_t vn = v[0];
          for (uint32_t k = 0; k < vn; ++k) {
            size_t pos = i + k;
            if (pos < n + 3 && v[1 + k] > hv[pos]) hv[pos] = v[1 + k];
          }
        }
      }
    }
  }

  for (size_t t = left_min_ ? left_min_ : 1; t < n; ++t) {
    if (n - t < right_min_) break;
    bool brk = is_exc ? hv[t + 1] != 0 : (hv[t + 1] & 1) != 0;
    if (brk) {
      breaks_out[t - 1] = 1;
      any = true;
    }
  }
  return any;
}

} // namespace hyphenation
