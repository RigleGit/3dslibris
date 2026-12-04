// MuPDF file streams skip fseek for seeks inside the buffered 4 KB window.
// Every read must still match the file bytes, wherever the seeks land.
#include <cstdio>
#include <cstdlib>
#include <vector>
extern "C" {
#include "mupdf/fitz.h"
}

static int failures = 0;

static void Expect(bool ok, const char *what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++failures;
  }
}

int main(int argc, char **argv) {
  if (argc != 2)
    return 2;
  const size_t kSize = 40000;
  std::vector<unsigned char> expected(kSize);
  unsigned seed = 12345u;
  for (size_t i = 0; i < kSize; ++i) {
    seed = seed * 1103515245u + 12345u;
    expected[i] = (unsigned char)(seed >> 16);
  }
  FILE *f = std::fopen(argv[1], "wb");
  if (!f || std::fwrite(expected.data(), 1, kSize, f) != kSize)
    return 2;
  std::fclose(f);

  fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
  fz_stream *stm = fz_open_file(ctx, argv[1]);
  Expect(fz_read_byte(ctx, stm) == expected[0], "first byte");
  // Backwards and forwards seeks inside and outside the first 4 KB buffer,
  // exactly at the buffer end, and at end of file.
  const long long offsets[] = {0,    7,    100,  4000, 4095, 4096, 4097, 1,
                               8191, 8192, 5000, 4999, 8200, 8100, 39999,
                               40000, 39990, 100, 12288, 12289, 12000};
  for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
    const long long off = offsets[i];
    fz_seek(ctx, stm, off, 0);
    Expect(fz_tell(ctx, stm) == off, "tell after seek");
    unsigned char got[64];
    const size_t want = off + 64 <= (long long)kSize ? 64 : (size_t)(kSize - off);
    const size_t n = fz_read(ctx, stm, got, want);
    Expect(n == want, "read length");
    for (size_t k = 0; k < n; ++k)
      Expect(got[k] == expected[off + k], "byte content");
    Expect(fz_tell(ctx, stm) == off + (long long)n, "tell after read");
  }
  // Short hops through one buffer, as xref object lookups do.
  fz_seek(ctx, stm, 20000, 0);
  for (int i = 0; i < 40; ++i) {
    const long long off = 20000 + (i * 73) % 5000;
    fz_seek(ctx, stm, off, 0);
    Expect(fz_read_byte(ctx, stm) == expected[off], "hop byte");
  }
  // Relative and from-end seeks still work.
  fz_seek(ctx, stm, 30000, 0);
  fz_seek(ctx, stm, -10, 1);
  Expect(fz_read_byte(ctx, stm) == expected[29990], "relative seek");
  fz_seek(ctx, stm, -5, 2);
  Expect(fz_read_byte(ctx, stm) == expected[kSize - 5], "seek from end");
  fz_drop_stream(ctx, stm);
  fz_drop_context(ctx);
  std::remove(argv[1]);
  if (failures)
    return 1;
  std::puts("PASS: MuPDF file stream seeks inside and outside the buffer");
  return 0;
}
