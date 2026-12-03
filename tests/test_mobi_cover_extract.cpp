// End-to-end tests for mobi_extract_cover over synthetic PDB/MOBI files.
// The Book instance and the thumbnail decoder are stubs; PDB parsing, record
// scanning, stb_image probing and the .mcm meta cache are the production code.
#include "book/book.h"
#include "formats/mobi/mobi.h"
#include "shared/cover_decode_utils.h"
#include "shared/status_reporter.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// Test hooks compiled into mobi_cover_extract.cpp (-DDSLIBRIS_TEST_HOOKS).
namespace mobi_cover_test_hooks {
extern unsigned long long bytes_read;
extern unsigned long long open_count;
extern unsigned long long max_record_read;
}

namespace {

[[noreturn]] void Fail(const std::string &msg) {
  std::fprintf(stderr, "FAIL: %s\n", msg.c_str());
  std::exit(1);
}

struct CountingReporter : IStatusReporter {
  int messages = 0;
  void PrintStatus(const char *) override { ++messages; }
  void PrintStatus(std::string) override { ++messages; }
};

CountingReporter g_reporter;
int g_decode_calls = 0;

typedef std::vector<unsigned char> Bytes;

void PutBE16(Bytes *b, size_t off, unsigned v) {
  (*b)[off] = (unsigned char)(v >> 8);
  (*b)[off + 1] = (unsigned char)v;
}
void PutBE32(Bytes *b, size_t off, unsigned v) {
  PutBE16(b, off, v >> 16);
  PutBE16(b, off + 2, v & 0xFFFF);
}

Bytes MakeRec0(unsigned text_records, unsigned first_image) {
  Bytes r(248, 0);
  PutBE16(&r, 0, 1);
  PutBE32(&r, 4, text_records * 4096);
  PutBE16(&r, 8, text_records);
  PutBE16(&r, 10, 4096);
  memcpy(&r[16], "MOBI", 4);
  PutBE32(&r, 20, 232);
  PutBE32(&r, 0x50, 0xFFFFFFFFu);  // first non-book
  PutBE32(&r, 0x6C, first_image);
  return r;
}

Bytes MakePdb(const std::vector<Bytes> &records) {
  Bytes out(78, 0);
  memcpy(&out[0], "fixture", 7);
  memcpy(&out[60], "BOOKMOBI", 8);
  PutBE16(&out, 76, (unsigned)records.size());
  size_t cursor = 78 + 8 * records.size() + 2;
  Bytes table;
  for (size_t i = 0; i < records.size(); ++i) {
    Bytes e(8, 0);
    PutBE32(&e, 0, (unsigned)cursor);
    e[5] = (unsigned char)((i + 1) >> 16);
    e[6] = (unsigned char)((i + 1) >> 8);
    e[7] = (unsigned char)(i + 1);
    table.insert(table.end(), e.begin(), e.end());
    cursor += records[i].size();
  }
  out.insert(out.end(), table.begin(), table.end());
  out.push_back(0);
  out.push_back(0);
  for (size_t i = 0; i < records.size(); ++i)
    out.insert(out.end(), records[i].begin(), records[i].end());
  return out;
}

unsigned Crc32(const unsigned char *p, size_t n) {
  unsigned c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; ++i) {
    c ^= p[i];
    for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
  }
  return ~c;
}

void AppendChunk(Bytes *png, const char *type, const Bytes &data) {
  Bytes chunk(4, 0);
  PutBE32(&chunk, 0, (unsigned)data.size());
  chunk.insert(chunk.end(), type, type + 4);
  chunk.insert(chunk.end(), data.begin(), data.end());
  Bytes crc_in(chunk.begin() + 4, chunk.end());
  Bytes crc(4, 0);
  PutBE32(&crc, 0, Crc32(crc_in.data(), crc_in.size()));
  chunk.insert(chunk.end(), crc.begin(), crc.end());
  png->insert(png->end(), chunk.begin(), chunk.end());
}

// Uncompressed (stored-deflate) 8-bit grey PNG, w x h.
Bytes MakePng(unsigned w, unsigned h) {
  Bytes png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  Bytes ihdr(13, 0);
  PutBE32(&ihdr, 0, w);
  PutBE32(&ihdr, 4, h);
  ihdr[8] = 8;
  AppendChunk(&png, "IHDR", ihdr);
  Bytes raw;
  for (unsigned y = 0; y < h; ++y) {
    raw.push_back(0);
    for (unsigned x = 0; x < w; ++x) raw.push_back((unsigned char)(x + y));
  }
  unsigned a = 1, b = 0;
  for (size_t i = 0; i < raw.size(); ++i) {
    a = (a + raw[i]) % 65521;
    b = (b + a) % 65521;
  }
  Bytes z = {0x78, 0x01};
  size_t pos = 0;
  while (pos < raw.size()) {
    size_t n = raw.size() - pos;
    if (n > 65535) n = 65535;
    z.push_back(pos + n == raw.size() ? 1 : 0);
    z.push_back((unsigned char)(n & 0xFF));
    z.push_back((unsigned char)(n >> 8));
    z.push_back((unsigned char)(~n & 0xFF));
    z.push_back((unsigned char)((~n >> 8) & 0xFF));
    z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
    pos += n;
  }
  unsigned adler = (b << 16) | a;
  z.push_back((unsigned char)(adler >> 24));
  z.push_back((unsigned char)(adler >> 16));
  z.push_back((unsigned char)(adler >> 8));
  z.push_back((unsigned char)adler);
  AppendChunk(&png, "IDAT", z);
  AppendChunk(&png, "IEND", Bytes());
  return png;
}

Bytes Filled(size_t n, const char *magic) {
  Bytes r(n, 0x5A);
  for (size_t i = 0; i < n; ++i) r[i] = (unsigned char)(0x21 + (i * 7) % 90);
  if (magic) memcpy(&r[0], magic, strlen(magic));
  return r;
}

void WriteFile(const std::string &path, const Bytes &data) {
  FILE *fp = fopen(path.c_str(), "wb");
  if (!fp) Fail("cannot write " + path);
  fwrite(data.data(), 1, data.size(), fp);
  fclose(fp);
}

Book *NewBook() {
  Book *book = (Book *)calloc(1, sizeof(Book));
  return book;
}

void ResetCounters() {
  mobi_cover_test_hooks::bytes_read = 0;
  mobi_cover_test_hooks::open_count = 0;
  mobi_cover_test_hooks::max_record_read = 0;
  g_decode_calls = 0;
  g_reporter.messages = 0;
}

void Expect(bool cond, const char *what) {
  if (!cond) Fail(what);
}

int CountMcm(const std::string &dir) {
  int n = 0;
  std::string cmd = "ls '" + dir + "' 2>/dev/null | grep -c '\\.mcm$'";
  FILE *p = popen(cmd.c_str(), "r");
  if (p) {
    char buf[32] = {0};
    if (fgets(buf, sizeof(buf), p)) n = atoi(buf);
    pclose(p);
  }
  return n;
}

const char *kCacheDir = "sdmc:/3ds/3dslibris/cache/mobi-cover";

void TestNoImagesShortCircuits(const std::string &dir) {
  std::vector<Bytes> recs;
  recs.push_back(MakeRec0(2, 0xFFFFFFFFu));
  recs.push_back(Filled(4096, NULL));
  recs.push_back(Filled(4096, NULL));
  // Trailing large records that must never be read when no images exist.
  recs.push_back(Filled(2 * 1024 * 1024, "SRCS"));
  recs.push_back(Filled(4096, "\xE9\x8E\r\n"));
  const std::string path = dir + "/noimg.mobi";
  WriteFile(path, MakePdb(recs));

  ResetCounters();
  Book *book = NewBook();
  Expect(mobi_extract_cover(book, path) == 5, "no-image MOBI should return 5");
  Expect(book->coverPixels == NULL, "no cover expected");
  Expect(mobi_cover_test_hooks::bytes_read < 16 * 1024,
         "no-image MOBI must not read record payloads (only rec0)");
  Expect(CountMcm(kCacheDir) == 1, "miss .mcm should be written");
  Expect(g_reporter.messages == 0, "release build must not emit status lines");

  ResetCounters();
  Expect(mobi_extract_cover(book, path) == 5, "second call should return 5");
  Expect(mobi_cover_test_hooks::open_count == 0,
         "second call must be served from the .mcm without opening the PDB");
  Expect(mobi_cover_test_hooks::bytes_read == 0, "second call reads nothing");
  free(book);
}

void TestLargeRecordsOnlyPrefixRead(const std::string &dir) {
  std::vector<Bytes> recs;
  recs.push_back(MakeRec0(1, 2));  // first_image set, but nothing decodes
  recs.push_back(Filled(4096, NULL));
  recs.push_back(Filled(2 * 1024 * 1024, "SRCS"));
  recs.push_back(Filled(2 * 1024 * 1024, NULL));
  recs.push_back(Filled(2 * 1024 * 1024, "BM"));  // implausible BMP header
  recs.push_back(Filled(3 * 1024 * 1024, NULL));
  const std::string path = dir + "/bigjunk.mobi";
  WriteFile(path, MakePdb(recs));

  ResetCounters();
  Book *book = NewBook();
  Expect(mobi_extract_cover(book, path) == 5, "junk-only MOBI should return 5");
  Expect(mobi_cover_test_hooks::max_record_read <= 512 * 1024,
         "no record may be read in full during scanning");
  Expect(mobi_cover_test_hooks::bytes_read <= 6 * 16 * 1024 * 2,
         "scan must read only bounded prefixes (each record probed once)");
  free(book);
}

void TestSmallImageExtracted(const std::string &dir) {
  std::vector<Bytes> recs;
  recs.push_back(MakeRec0(1, 2));
  recs.push_back(Filled(4096, NULL));
  recs.push_back(MakePng(80, 120));
  recs.push_back(Filled(2 * 1024 * 1024, "SRCS"));
  const std::string path = dir + "/img.mobi";
  WriteFile(path, MakePdb(recs));

  ResetCounters();
  Book *book = NewBook();
  Expect(mobi_extract_cover(book, path) == 0, "image MOBI should return 0");
  Expect(book->coverPixels != NULL, "cover pixels should be set");
  Expect(g_decode_calls == 1, "exactly one decode");
  Expect(mobi_cover_test_hooks::max_record_read < 64 * 1024,
         "winner is small, the SRCS record must not be read");
  free(book->coverPixels);
  free(book);

  // Cached hit path.
  ResetCounters();
  book = NewBook();
  Expect(mobi_extract_cover(book, path) == 0, "cached call should return 0");
  Expect(book->coverPixels != NULL, "cached call sets cover");
  free(book->coverPixels);
  free(book);
}

}  // namespace

IStatusReporter *Book::GetStatusReporter() { return &g_reporter; }

namespace cover_decode_utils {
bool DecodeImageToCoverThumb(Book *book, const unsigned char *data,
                             std::size_t size, int) {
  ++g_decode_calls;
  int w = 0, h = 0;
  (void)data;
  (void)size;
  w = 1;
  h = 1;
  book->coverPixels = (u16 *)calloc((size_t)w * h, sizeof(u16));
  return book->coverPixels != NULL;
}
}  // namespace cover_decode_utils

int main() {
  char tmpl[] = "/tmp/mobi-cover-test-XXXXXX";
  if (!mkdtemp(tmpl)) Fail("mkdtemp");
  const std::string dir = tmpl;
  if (chdir(dir.c_str()) != 0) Fail("chdir");
  if (system("mkdir -p 'sdmc:/3ds/3dslibris/cache/mobi-cover'") != 0)
    Fail("mkdir cache");

  TestNoImagesShortCircuits(dir);
  TestLargeRecordsOnlyPrefixRead(dir);
  TestSmallImageExtracted(dir);

  if (system(("rm -rf '" + dir + "'").c_str()) != 0) return 1;
  std::puts("mobi cover extract tests passed");
  return 0;
}
