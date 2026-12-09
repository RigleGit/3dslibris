#include "formats/common/zip_image_batch_probe.h"

#include "stb_image.h"

#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <zlib.h>

namespace zip_image_batch {
namespace {

const size_t kProbeLimit = 64 * 1024;       // same cap as the per-entry probe
const uint32_t kMaxEntryBytes = 4u * 1024 * 1024;
const uint32_t kMaxGapBytes = 32 * 1024;    // larger gaps become a seek
const size_t kLocalHeaderBytes = 30;
const size_t kCentralHeaderBytes = 46;
const size_t kExtraGuess = 32;

struct Entry {
  std::string key;
  uint32_t header_offset;
  uint32_t comp_size;
  uint32_t uncomp_size;
  uint16_t method;
  uint16_t flags;
  uint16_t name_len;
};

inline uint16_t Le16(const unsigned char *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}
inline uint32_t Le32(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

// A sliding read window over the archive. Each refill is one reader call
// (plus retries on short reads).
class Window {
public:
  Window(ReadAtFn read, void *ctx, uint32_t size, size_t cap, Stats *stats)
      : read_(read), ctx_(ctx), size_(size), cap_(cap), buf_(NULL), start_(0),
        have_(0), stats_(stats) {
    buf_ = (unsigned char *)malloc(cap_);
  }
  ~Window() { free(buf_); }
  bool ok() const { return buf_ != NULL; }

  // Returns bytes at `off` with at least `len` valid (clamped to the window
  // and the file end), or NULL. `hint` is how much a refill should try to
  // fetch so following entries are served from the same read.
  const unsigned char *Get(uint32_t off, size_t len, size_t hint,
                           size_t *avail) {
    if (off >= size_ || !buf_)
      return NULL;
    const size_t file_left = (size_t)(size_ - off);
    len = std::min(std::min(len, cap_), file_left);
    if (have_ > 0 && off >= start_ && (uint64_t)off < (uint64_t)start_ + have_) {
      const size_t left = (size_t)((uint64_t)start_ + have_ - off);
      if (left >= len) {
        *avail = left;
        return buf_ + (off - start_);
      }
    }
    const size_t want =
        std::min(std::min(std::max(len, hint), cap_), file_left);
    size_t got = 0;
    while (got < want) {
      const int n = read_(ctx_, off + (uint32_t)got, buf_ + got,
                          (unsigned)(want - got));
      if (stats_) {
        stats_->reads++;
        if (n > 0)
          stats_->bytes_read += (unsigned)n;
      }
      if (n <= 0)
        break;
      got += (size_t)n;
    }
    start_ = off;
    have_ = got;
    if (got < len) {
      have_ = 0;
      return NULL;
    }
    *avail = have_;
    return buf_;
  }

private:
  ReadAtFn read_;
  void *ctx_;
  uint32_t size_;
  size_t cap_;
  unsigned char *buf_;
  uint32_t start_;
  size_t have_;
  Stats *stats_;
};

// Same test as epub_image_utils::LooksLikeSvgWrapper on the payload prefix.
bool LooksLikeSvg(const unsigned char *p, size_t n) {
  n = std::min((size_t)512, n);
  for (size_t i = 0; i + 4 <= n; ++i) {
    if (p[i] == '<' && (p[i + 1] | 0x20) == 's' && (p[i + 2] | 0x20) == 'v' &&
        (p[i + 3] | 0x20) == 'g')
      return true;
  }
  return false;
}

bool Sized(const unsigned char *p, size_t n, Dim *dim) {
  int w = 0, h = 0, c = 0;
  if (n > 0 && stbi_info_from_memory(p, (int)n, &w, &h, &c) != 0 && w > 0 &&
      h > 0) {
    dim->width = w;
    dim->height = h;
    return true;
  }
  return false;
}

// Locates the central directory via the end-of-central-directory record.
bool FindCentralDirectory(Window *win, uint32_t archive_size, uint32_t *cd_off,
                          uint32_t *cd_size, unsigned *count) {
  if (archive_size < 22)
    return false;
  const size_t tail = std::min((size_t)archive_size, (size_t)(22 + 65535));
  size_t avail = 0;
  const uint32_t tail_off = archive_size - (uint32_t)tail;
  const unsigned char *p = win->Get(tail_off, tail, tail, &avail);
  if (!p)
    return false;
  const size_t n = std::min(avail, tail);
  for (size_t i = n - 22 + 1; i-- > 0;) {
    if (Le32(p + i) != 0x06054b50u)
      continue;
    const size_t comment = Le16(p + i + 20);
    if (i + 22 + comment > n)
      continue;
    const unsigned total = Le16(p + i + 10);
    const uint32_t size = Le32(p + i + 12);
    const uint32_t off = Le32(p + i + 16);
    if (total == 0xFFFF || size == 0xFFFFFFFFu || off == 0xFFFFFFFFu)
      return false; // zip64
    if (Le16(p + i + 4) != 0 || Le16(p + i + 6) != 0)
      return false; // multi-disk
    if ((uint64_t)off + size > archive_size)
      return false;
    *cd_off = off;
    *cd_size = size;
    *count = total;
    return true;
  }
  return false;
}

bool ReadCentralDirectory(Window *win, uint32_t cd_off, uint32_t cd_size,
                          unsigned count, std::vector<Entry> *entries) {
  uint32_t pos = cd_off;
  const uint32_t end = cd_off + cd_size;
  for (unsigned i = 0; i < count; ++i) {
    if ((uint64_t)pos + kCentralHeaderBytes > end)
      return false;
    size_t avail = 0;
    const unsigned char *p =
        win->Get(pos, kCentralHeaderBytes, (size_t)(end - pos), &avail);
    if (!p || Le32(p) != 0x02014b50u)
      return false;
    const uint16_t nl = Le16(p + 28), el = Le16(p + 30), cl = Le16(p + 32);
    const size_t total = kCentralHeaderBytes + nl + el + cl;
    if ((uint64_t)pos + total > end)
      return false;
    Entry e;
    e.flags = Le16(p + 8);
    e.method = Le16(p + 10);
    e.comp_size = Le32(p + 20);
    e.uncomp_size = Le32(p + 24);
    e.header_offset = Le32(p + 42);
    e.name_len = nl;
    std::string name;
    if (nl > 0) {
      p = win->Get(pos, kCentralHeaderBytes + nl, (size_t)(end - pos), &avail);
      if (!p)
        return false;
      name.assign((const char *)p + kCentralHeaderBytes, nl);
    }
    if (IsProbeableImageName(name)) {
      e.key = NormalizeKey(name);
      entries->push_back(e);
    }
    pos += (uint32_t)total;
  }
  return true;
}

bool EntryLess(const Entry &a, const Entry &b) {
  return a.header_offset < b.header_offset;
}

size_t NeededBytes(const Entry &e) {
  return kLocalHeaderBytes + e.name_len + kExtraGuess +
         std::min((size_t)e.comp_size, kProbeLimit + 1024);
}

// How far a refill at entry `i` should read so that the following entries
// (until a big gap or the window is full) are served from the same read.
size_t HintFor(const std::vector<Entry> &v, size_t i, size_t cap) {
  const uint32_t start = v[i].header_offset;
  uint64_t end = (uint64_t)start + NeededBytes(v[i]);
  for (size_t j = i + 1; j < v.size(); ++j) {
    if (v[j].header_offset > end + kMaxGapBytes)
      break;
    const uint64_t e = (uint64_t)v[j].header_offset + NeededBytes(v[j]);
    if (e - start > cap)
      break;
    end = std::max(end, e);
  }
  return (size_t)(end - start);
}

// Sizes one entry. `out` is a kProbeLimit-byte scratch buffer.
bool ProbeEntry(Window *win, const Entry &e, size_t hint, unsigned char *out,
                z_stream *zs, Dim *dim) {
  if ((e.flags & 1) || e.uncomp_size == 0 || e.uncomp_size > kMaxEntryBytes)
    return false;
  if (e.method != 0 && e.method != 8)
    return false;
  if (e.method == 0 && e.comp_size != e.uncomp_size)
    return false;

  size_t avail = 0;
  const unsigned char *h =
      win->Get(e.header_offset, kLocalHeaderBytes, hint, &avail);
  if (!h || Le32(h) != 0x04034b50u)
    return false;
  const uint32_t data_off = e.header_offset + (uint32_t)kLocalHeaderBytes +
                            Le16(h + 26) + Le16(h + 28);

  const size_t limit = std::min((size_t)e.uncomp_size, kProbeLimit);
  static const size_t kSteps[] = {4 * 1024, 16 * 1024, 64 * 1024};
  const size_t nsteps = sizeof(kSteps) / sizeof(kSteps[0]);

  const unsigned char *stored = NULL;
  if (e.method == 0) {
    stored = win->Get(data_off, limit, hint, &avail);
    if (!stored || avail < limit)
      return false;
  } else {
    if (inflateReset(zs) != Z_OK)
      return false;
  }
  zs->avail_in = 0;
  uint32_t c_off = data_off;
  const uint32_t c_end = data_off + e.comp_size;

  size_t have = 0;
  for (size_t step = 0; step < nsteps; ++step) {
    const size_t target =
        (step + 1 == nsteps) ? limit : std::min(limit, kSteps[step]);
    if (target <= have)
      continue;
    bool eof = false;
    if (e.method == 0) {
      have = target;
    } else {
      zs->next_out = out + have;
      zs->avail_out = (uInt)(target - have);
      while (zs->avail_out > 0) {
        if (zs->avail_in == 0) {
          if (c_off >= c_end) {
            eof = true;
            break;
          }
          size_t got = 0;
          const unsigned char *p = win->Get(c_off, 1, hint, &got);
          if (!p)
            return false;
          const size_t take = std::min(got, (size_t)(c_end - c_off));
          zs->next_in = (Bytef *)p;
          zs->avail_in = (uInt)take;
          c_off += (uint32_t)take;
        }
        const int r = inflate(zs, Z_NO_FLUSH);
        if (r == Z_STREAM_END) {
          eof = true;
          break;
        }
        if (r != Z_OK && r != Z_BUF_ERROR)
          return false;
      }
      have = target - zs->avail_out;
    }
    const unsigned char *data = stored ? stored : out;
    if (Sized(data, have, dim))
      return !LooksLikeSvg(data, have);
    if (eof || have >= limit)
      return false;
  }
  return false;
}

} // namespace

std::string NormalizeKey(const std::string &name) {
  std::string k;
  k.reserve(name.size());
  for (size_t i = 0; i < name.size(); ++i) {
    char c = name[i];
    if (c == '\\')
      c = '/';
    if (c >= 'A' && c <= 'Z')
      c = (char)(c - 'A' + 'a');
    k.push_back(c);
  }
  return k;
}

bool IsProbeableImageName(const std::string &name) {
  const size_t dot = name.rfind('.');
  if (dot == std::string::npos || name[name.size() - 1] == '/')
    return false;
  std::string ext;
  for (size_t i = dot + 1; i < name.size(); ++i) {
    char c = name[i];
    if (c >= 'A' && c <= 'Z')
      c = (char)(c - 'A' + 'a');
    ext.push_back(c);
  }
  return ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "gif" ||
         ext == "bmp" || ext == "webp";
}

bool ProbeArchive(ReadAtFn read, void *ctx, uint32_t archive_size,
                  size_t window, unsigned min_entries, DimMap *out,
                  Stats *stats) {
  if (!read || !out)
    return false;
  Stats local;
  if (!stats)
    stats = &local;
  memset(stats, 0, sizeof(*stats));
  window = std::max((size_t)64 * 1024, std::min(window, (size_t)1024 * 1024));

  Window win(read, ctx, archive_size, window, stats);
  if (!win.ok())
    return false;
  uint32_t cd_off = 0, cd_size = 0;
  unsigned count = 0;
  if (!FindCentralDirectory(&win, archive_size, &cd_off, &cd_size, &count))
    return false;
  std::vector<Entry> entries;
  if (!ReadCentralDirectory(&win, cd_off, cd_size, count, &entries))
    return false;
  std::sort(entries.begin(), entries.end(), EntryLess);
  stats->entries = (unsigned)entries.size();
  if (entries.empty() || entries.size() < min_entries)
    return true; // too few images for a batch to beat per-entry probing

  unsigned char *scratch = (unsigned char *)malloc(kProbeLimit);
  z_stream zs;
  memset(&zs, 0, sizeof(zs));
  if (!scratch || inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
    free(scratch);
    return false;
  }
  for (size_t i = 0; i < entries.size(); ++i) {
    Dim d = {0, 0};
    if (out->find(entries[i].key) != out->end())
      continue; // first duplicate wins, as in the zip index
    if (ProbeEntry(&win, entries[i], HintFor(entries, i, window), scratch, &zs,
                   &d)) {
      (*out)[entries[i].key] = d;
      stats->sized++;
    }
  }
  inflateEnd(&zs);
  free(scratch);
  return true;
}

int ReadAtFile(void *ctx, uint32_t offset, unsigned char *dst, unsigned n) {
  FILE *fp = (FILE *)ctx;
  if (fseek(fp, (long)offset, SEEK_SET) != 0)
    return -1;
  return (int)fread(dst, 1, n, fp);
}

bool ProbeArchiveFile(const char *path, size_t window, unsigned min_entries,
                      DimMap *out, Stats *stats) {
  FILE *fp = fopen(path, "rb");
  if (!fp)
    return false;
  bool ok = false;
  if (fseek(fp, 0, SEEK_END) == 0) {
    const long size = ftell(fp);
    if (size > 0 && (unsigned long)size < 0xFFFFFFFFul)
      ok = ProbeArchive(ReadAtFile, fp, (uint32_t)size, window, min_entries, out,
                        stats);
  }
  fclose(fp);
  return ok;
}

} // namespace zip_image_batch
