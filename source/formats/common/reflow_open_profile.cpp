#include "formats/common/reflow_open_profile.h"
#include <cstdio>

namespace reflow_open_profile {
namespace {
const unsigned long long kMiB = 1024ULL * 1024ULL;
// Page tokens are u32 per source character plus per-page bookkeeping.
const unsigned kTokenBytes = 4;
// Bytes of codec/staging/index scratch kept by the cache writer.
const unsigned long long kWriterScratch = 512ULL * 1024ULL;
// Fast needs this many times the estimate free: allocator fragmentation and
// string growth by doubling make a tight fit unsafe.
const unsigned kMarginNum = 3, kMarginDen = 2;
const unsigned long long kFloorNew = 8 * kMiB, kFloorOld = 6 * kMiB;
// What Safe leaves for the rest of the application.
const unsigned long long kSafeReserve = 2 * kMiB;
// Largest source for which the up-front estimate is trusted.
const unsigned long long kMaxFast = 24 * kMiB;
} // namespace

unsigned long long LargestBlock(unsigned long long cap,
                                unsigned long long resolution, ProbeFn probe,
                                void *context) {
  if (!probe || !cap)
    return 0;
  if (!resolution)
    resolution = 1;
  if (probe(cap, context))
    return cap;
  unsigned long long low = 0, high = cap; // low fits (or 0), high does not
  while (high - low > resolution) {
    const unsigned long long mid = low + (high - low) / 2;
    if (probe(mid, context))
      low = mid;
    else
      high = mid;
  }
  return low;
}

unsigned long long EstimateFastPeak(const Inputs &in) {
  const unsigned long long file = in.file_size;
  // MOBI: text_len is the uncompressed text; otherwise assume the file size
  // (FB2/plain XML expands to roughly its own size in text).
  const unsigned long long text = in.text_len ? in.text_len : file;
  const unsigned long long merged = in.format == Mobi ? text : 0;
  const unsigned long long utf8 = text + text / 4; // legacy -> UTF-8 growth
  // The three stages that overlap, largest wins:
  //   decode:  raw + merged + utf8
  //   markup:  raw + utf8 + extracted text
  //   paging:  extracted text + page tokens + writer scratch
  const unsigned long long decode = file + merged + utf8;
  const unsigned long long markup = file + utf8 + text;
  const unsigned long long paging =
      text + text * kTokenBytes + text / 16 + kWriterScratch;
  unsigned long long peak = decode > markup ? decode : markup;
  if (paging > peak)
    peak = paging;
  if (in.format == Fb2) {
    // Expat feeds 64 KiB windows: the file is not held whole.
    const unsigned long long fb2 = text * kTokenBytes + text / 16 + kWriterScratch;
    peak = fb2;
  }
  return peak;
}

unsigned long long RequiredFor(const Inputs &in) {
  return EstimateFastPeak(in) * kMarginNum / kMarginDen +
         (in.new3ds ? kFloorNew : kFloorOld);
}

unsigned long long EstimateSafePeak(const Inputs &in) {
  // The stages Stream removes: source, merged text and UTF-8 text resident
  // together. The page tokens that follow are needed by every tier, so they
  // do not decide between Safe and Stream.
  const unsigned long long file = in.file_size;
  const unsigned long long text = in.text_len ? in.text_len : file;
  const unsigned long long utf8 = text + text / 4;
  const unsigned long long decode = file + (in.format == Mobi ? text : 0) + utf8;
  const unsigned long long markup = file + utf8 + text;
  return decode > markup ? decode : markup;
}

unsigned long long RequiredForSafe(const Inputs &in) {
  return EstimateSafePeak(in) + kSafeReserve;
}

Profile StreamProfile() {
  Profile p;
  p.tier = Stream;
  return p;
}

Profile SafeProfile() {
  Profile p;
  p.tier = Safe;
  return p;
}

Profile Choose(const Inputs &in) {
  Profile p = SafeProfile();
  p.estimated_peak = EstimateFastPeak(in);
  p.required = RequiredFor(in);
  if (in.format == Epub) {
    // EPUB keeps its own pipeline; only the tier is reported. Its Step() is
    // one spine document, usually a few ms, so a longer frame budget batches
    // short documents instead of presenting a frame after each one. Long
    // documents still end the frame on their own, as before.
    p.frame_budget_ms = 45;
    return p;
  }
  // Safe does not fit either: MOBI streams its records from the file instead.
  const bool stream = in.format == Mobi && in.file_size && in.free_bytes &&
                      in.free_bytes < RequiredForSafe(in);
  if (!in.file_size || in.file_size > kMaxFast || !in.free_bytes ||
      in.free_bytes < p.required) {
    if (!stream)
      return p;
    Profile sp = StreamProfile();
    sp.estimated_peak = p.estimated_peak;
    sp.required = p.required;
    return sp;
  }
  p.tier = Fast;
  p.read_chunk = 256 * 1024;
  p.reserve_raw = true;
  p.page_budget_ms = 25;
  p.page_budget_pages = 0;
  p.flush_words = 131072;
  p.writer_budget_ms = 25;
  // One slice may overrun the budget by its own length (25 ms), keeping a
  // frame near 70 ms before the splash redraw.
  p.frame_budget_ms = 45;
  return p;
}

const char *TierName(Tier tier) {
  return tier == Fast ? "fast" : tier == Stream ? "stream" : "safe";
}

size_t Describe(char *out, size_t size, const Inputs &in, const Profile &p) {
  if (!out || !size)
    return 0;
  const int n = snprintf(
      out, size,
      "tier=%s fmt=%u dev=%s file=%llu text=%llu free=%llu est=%llu need=%llu "
      "read=%u pages=%u/%u flush=%u frame=%u comp=%u val=%u",
      TierName(p.tier), (unsigned)in.format, in.new3ds ? "new" : "old",
      in.file_size, in.text_len, in.free_bytes, p.estimated_peak, p.required,
      p.read_chunk, p.page_budget_ms, p.page_budget_pages, p.flush_words,
      p.frame_budget_ms,
      p.compress ? 1u : 0u, (unsigned)p.validation);
  return n < 0 ? 0 : (size_t)n < size ? (size_t)n : size - 1;
}
} // namespace reflow_open_profile
