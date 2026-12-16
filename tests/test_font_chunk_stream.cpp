#include "test_assert.h"
#include "ui/font_chunk_stream.h"
#include "ui/font_memory_policy.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SIZES_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <unistd.h>
#include <vector>

using font_chunk::ChunkFile;
using font_chunk::kChunkBytes;

static std::string MakeFile(size_t bytes, std::vector<unsigned char> *data) {
  const char *tmp = getenv("TMPDIR");
  std::string path = std::string(tmp ? tmp : "/tmp") + "/chunkXXXXXX";
  std::vector<char> buf(path.begin(), path.end());
  buf.push_back(0);
  int fd = mkstemp(buf.data());
  test::ExpectTrue("mkstemp", fd >= 0);
  data->resize(bytes);
  uint32_t x = 12345;
  for (size_t i = 0; i < bytes; ++i) {
    x = x * 1664525u + 1013904223u;
    (*data)[i] = (unsigned char)(x >> 24);
  }
  test::ExpectTrue("write", write(fd, data->data(), bytes) == (ssize_t)bytes);
  close(fd);
  return std::string(buf.data());
}

static void TestPureReads() {
  std::vector<unsigned char> ref;
  const size_t total = kChunkBytes * 5 + 1234;
  const std::string path = MakeFile(total, &ref);
  ChunkFile *cf = ChunkFile::Open(path.c_str(), 100);
  test::ExpectTrue("open", cf != nullptr);
  test::ExpectEq("cap clamps to chunk count", (int)cf->Capacity(), 6);
  test::ExpectEq("size", (int)cf->Size(), (int)total);

  // Random-access reads match the file, including cross-chunk spans.
  uint32_t x = 99;
  std::vector<unsigned char> out(200000);
  for (int i = 0; i < 400; ++i) {
    x = x * 1664525u + 1013904223u;
    unsigned long off = (x >> 8) % total;
    x = x * 1664525u + 1013904223u;
    unsigned long n = (x >> 8) % 150000;
    unsigned long want = off + n > total ? total - off : n;
    unsigned long got = cf->Read(off, out.data(), n);
    test::ExpectTrue("len", got == (n == 0 ? 0 : want));
    test::ExpectTrue("bytes", memcmp(out.data(), ref.data() + off, got) == 0);
  }
  test::ExpectEq("all loaded once", (int)cf->Loads(), 6);
  test::ExpectEq("bytes read == file", (int)cf->BytesRead(), (int)total);

  // Explicit cross-chunk boundary read.
  unsigned char b[16];
  test::ExpectTrue("cross", cf->Read(kChunkBytes - 8, b, 16) == 16);
  test::ExpectTrue("cross bytes",
                   memcmp(b, ref.data() + kChunkBytes - 8, 16) == 0);
  // Seek-only call, past EOF, short read at EOF.
  test::ExpectTrue("seek", cf->Read(10, b, 0) == 0);
  test::ExpectTrue("past eof", cf->Read(total, b, 4) == 0);
  test::ExpectTrue("short eof", cf->Read(total - 3, b, 16) == 3);
  test::ExpectTrue("eof bytes", memcmp(b, ref.data() + total - 3, 3) == 0);
  delete cf;

  // LRU with two slots: A,B resident; touch A; load C evicts B.
  cf = ChunkFile::Open(path.c_str(), 2);
  test::ExpectTrue("open2", cf != nullptr);
  cf->Read(0, b, 1);                  // chunk 0
  cf->Read(kChunkBytes, b, 1);        // chunk 1
  cf->Read(0, b, 1);                  // touch 0
  test::ExpectEq("loads", (int)cf->Loads(), 2);
  cf->Read(2 * kChunkBytes, b, 1);    // evicts chunk 1
  test::ExpectEq("loads", (int)cf->Loads(), 3);
  cf->Read(0, b, 1);                  // still resident
  test::ExpectEq("chunk 0 kept", (int)cf->Loads(), 3);
  cf->Read(kChunkBytes, b, 1);        // reload
  test::ExpectEq("chunk 1 evicted", (int)cf->Loads(), 4);
  test::ExpectEq("resident", (int)cf->Resident(), 2);
  // Data stays correct across eviction churn.
  for (int i = 0; i < 50; ++i) {
    size_t c = (size_t)(i * 7) % 6;
    unsigned long off = c * kChunkBytes + 5;
    test::ExpectTrue("churn", cf->Read(off, b, 8) == 8 &&
                                  memcmp(b, ref.data() + off, 8) == 0);
  }
  delete cf;

  // Read failure: file truncated after open returns 0 bytes, not garbage.
  cf = ChunkFile::Open(path.c_str(), 2);
  test::ExpectTrue("open3", cf != nullptr);
  test::ExpectTrue("truncate", truncate(path.c_str(), kChunkBytes) == 0);
  test::ExpectTrue("fail read", cf->Read(3 * kChunkBytes, b, 8) == 0);
  test::ExpectTrue("good chunk still reads", cf->Read(0, b, 8) == 8);
  delete cf;

  test::ExpectTrue("no file", ChunkFile::Open("/nonexistent/x", 2) == nullptr);
  test::ExpectTrue("zero cap", ChunkFile::Open(path.c_str(), 0) == nullptr);
  remove(path.c_str());
  const std::string empty = MakeFile(0, &ref);
  test::ExpectTrue("empty", ChunkFile::Open(empty.c_str(), 2) == nullptr);
  remove(empty.c_str());
}

static void TestPolicy() {
  using namespace font_memory;
  const uint32_t MB = 1024u * 1024u;
  test::ExpectEq("old 4.5M", (int)FallbackChunkCapacity(false, 4500 * 1024, 64 * MB), 71);
  test::ExpectEq("old low ram", (int)FallbackChunkCapacity(false, 4500 * 1024, 20 * MB), 4);
  test::ExpectEq("old too big", (int)FallbackChunkCapacity(false, 9 * MB, 64 * MB), 4);
  test::ExpectEq("empty", (int)FallbackChunkCapacity(true, 0, 64 * MB), 0);
  test::ExpectEq("new 305k", (int)FallbackChunkCapacity(true, 305 * 1024, 64 * MB), 5);
  test::ExpectEq("new 4.5M", (int)FallbackChunkCapacity(true, 4500 * 1024, 64 * MB), 71);
  test::ExpectEq("too big", (int)FallbackChunkCapacity(true, 9 * MB, 64 * MB), 0);
  test::ExpectEq("8M ok", (int)FallbackChunkCapacity(true, 8 * MB, 64 * MB), 128);
  test::ExpectEq("low ram", (int)FallbackChunkCapacity(true, 4500 * 1024, 20 * MB), 0);
  test::ExpectEq("ram edge", (int)FallbackChunkCapacity(true, MB, 17 * MB), 16);
  test::ExpectEq("ram edge-1", (int)FallbackChunkCapacity(true, MB, 17 * MB - 1), 0);
  test::ExpectEq("below margin", (int)FallbackChunkCapacity(true, 1, 8 * MB), 0);
}

static unsigned long StreamRead(FT_Stream s, unsigned long off,
                                unsigned char *buf, unsigned long n) {
  return ((ChunkFile *)s->descriptor.pointer)->Read(off, buf, n);
}

static void TestFreeType() {
  const char *dir = getenv("TEST_FONT_DIR");
  test::ExpectTrue("TEST_FONT_DIR", dir != nullptr);
  const std::string font = std::string(dir) + "/DroidSansFallbackFull.ttf";
  FT_Library lib;
  test::ExpectEq("ft init", FT_Init_FreeType(&lib), 0);
  FT_Face direct = nullptr;
  test::ExpectEq("direct", FT_New_Face(lib, font.c_str(), 0, &direct), 0);

  ChunkFile *cf = ChunkFile::Open(font.c_str(), 4);
  test::ExpectTrue("chunk open", cf != nullptr);
  FT_StreamRec rec;
  memset(&rec, 0, sizeof(rec));
  rec.size = cf->Size();
  rec.descriptor.pointer = cf;
  rec.read = StreamRead;
  FT_Open_Args args;
  memset(&args, 0, sizeof(args));
  args.flags = FT_OPEN_STREAM;
  args.stream = &rec;
  FT_Face via = nullptr;
  test::ExpectEq("stream face", FT_Open_Face(lib, &args, 0, &via), 0);
  test::ExpectEq("pix a", FT_Set_Pixel_Sizes(direct, 0, 16), 0);
  test::ExpectEq("pix b", FT_Set_Pixel_Sizes(via, 0, 16), 0);
  const unsigned long chars[] = {0x4E2D, 0x6587, 0x3042, 0xAC00, 0x41, 0x2F804};
  for (unsigned long ch : chars) {
    FT_UInt ga = FT_Get_Char_Index(direct, ch);
    FT_UInt gb = FT_Get_Char_Index(via, ch);
    test::ExpectTrue("glyph index", ga == gb);
    if (!ga)
      continue;
    test::ExpectEq("load a", FT_Load_Glyph(direct, ga, FT_LOAD_DEFAULT), 0);
    test::ExpectEq("load b", FT_Load_Glyph(via, gb, FT_LOAD_DEFAULT), 0);
    test::ExpectTrue("advance",
                     direct->glyph->advance.x == via->glyph->advance.x);
    test::ExpectTrue("bitmap w",
                     direct->glyph->metrics.width == via->glyph->metrics.width);
  }
  test::ExpectTrue("chunks loaded", cf->Loads() > 0);
  FT_Done_Face(via);
  delete cf;
  FT_Done_Face(direct);
  FT_Done_FreeType(lib);
}

int main() {
  TestPureReads();
  TestPolicy();
  TestFreeType();
  printf("test_font_chunk_stream OK\n");
  return 0;
}
