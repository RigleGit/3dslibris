#include "formats/cbz/cbz_decode.h"
#include "test_assert.h"

extern "C" {
#include "mupdf/fitz/buffer.h"
#include "mupdf/fitz/context.h"
}

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <cassert>
#include <iterator>
#include <vector>

namespace {
bool input_is_borrowed = false;
size_t buffer_bytes = 0;
unsigned buffer_calls = 0;
unsigned context_drop_calls = 0;
unsigned teardown_errors = 0;

void NoLock(void *, int) {}

void RecordTeardownError(void *, const char *) { ++teardown_errors; }

fz_buffer *RecordStorage(fz_context *ctx, fz_buffer *buffer,
                         const unsigned char *input, size_t size) {
  unsigned char *storage = nullptr;
  buffer_bytes = fz_buffer_storage(ctx, buffer, &storage);
  input_is_borrowed = storage == input && buffer_bytes == size;
  ++buffer_calls;
  return buffer;
}

std::vector<unsigned char> ReadFile(const char *path) {
  std::ifstream file(path, std::ios::binary);
  test::ExpectTrue("MuPDF image fixture opens", file.good());
  return std::vector<unsigned char>((std::istreambuf_iterator<char>(file)),
                                    std::istreambuf_iterator<char>());
}

void DecodeAndCheckInput(std::vector<unsigned char> &bytes, bool expected_ok,
                         CbzDecodedPage *page) {
  const std::vector<unsigned char> before = bytes;
  buffer_calls = 0;
  buffer_bytes = 0;
  input_is_borrowed = false;
  context_drop_calls = 0;
  teardown_errors = 0;
  test::ExpectTrue("MuPDF decode result", DecodeCbzPageImage(bytes, 5, 240, 400, page) == expected_ok);
  test::ExpectTrue("MuPDF cleanup leaves caller bytes intact", bytes == before);
  test::ExpectEqU("MuPDF context is released once when created", context_drop_calls,
                  bytes.empty() ? 0 : 1);
  test::ExpectEqU("handled decode errors are consumed before context teardown",
                  teardown_errors, 0);
  if (!bytes.empty()) {
    test::ExpectEqU("one compressed buffer header per decode", buffer_calls, 1);
    test::ExpectEqU64("buffer spans original compressed entry", buffer_bytes, bytes.size());
    test::ExpectTrue("MuPDF buffer borrows actual caller storage without a copy", input_is_borrowed);
  }
  if (!expected_ok) {
    test::ExpectEq("failed MuPDF decode clears width", page->original_width, 0);
    test::ExpectEq("failed MuPDF decode clears height", page->original_height, 0);
    test::ExpectTrue("failed MuPDF decode clears bitmap", page->source_bitmap.pixels.empty());
    test::ExpectTrue("failed MuPDF decode supplies diagnostic", GetLastCbzDecodeError()[0] != '\0');
  } else {
    test::ExpectTrue("MuPDF recovery clears diagnostic", GetLastCbzDecodeError()[0] == '\0');
    test::ExpectEq("MuPDF source width", page->original_width, 8);
    test::ExpectEq("MuPDF source height", page->original_height, 8);
    test::ExpectEq("MuPDF bitmap width", page->source_bitmap.width, 8);
    test::ExpectEq("MuPDF bitmap height", page->source_bitmap.height, 8);
    test::ExpectEqU64("MuPDF RGB565 sample count", page->source_bitmap.pixels.size(), 64);
  }
}
}

// Only the platform lock boundary is substituted. Buffers/images/pixmaps use
// the real bundled MuPDF library, including its own error and cleanup paths.
fz_locks_context g_mupdf_locks_ctx = {nullptr, NoLock, NoLock};
void InitMuPdfLocks() {}

// The runner interposes only application calls and delegates to real MuPDF.
// Observe storage and errors reported by real context teardown, without
// consuming any error in the interceptor. No decoder behavior is simulated.
extern "C" fz_buffer *TestMuPdfCopiedBuffer(fz_context *ctx, const unsigned char *data, size_t size) {
  return RecordStorage(ctx, fz_new_buffer_from_copied_data(ctx, data, size), data, size);
}
extern "C" fz_buffer *TestMuPdfSharedBuffer(fz_context *ctx, const unsigned char *data, size_t size) {
  return RecordStorage(ctx, fz_new_buffer_from_shared_data(ctx, data, size), data, size);
}
extern "C" void TestMuPdfDropContext(fz_context *ctx) {
  ++context_drop_calls;
  fz_set_error_callback(ctx, RecordTeardownError, nullptr);
  fz_drop_context(ctx);
}

static bool AcceptDecodedSamples(void *opaque, const raster_image::Rgb8View &s,
                                  float w, float h) {
  assert(s.Valid() && s.width == 8 && s.height == 8 && w == 8 && h == 8);
  assert(s.Pixel(0, 0) == 20 && s.Pixel(7, 7) == ((28 << 11) | (56 << 5) | 20));
  return *static_cast<bool *>(opaque);
}
int Rgb565Channel(uint16_t pixel, int channel) {
  if (channel == 0)
    return (pixel >> 11) << 1; // 5 -> 6 bits, comparable to green
  if (channel == 1)
    return (pixel >> 5) & 63;
  return (pixel & 31) << 1;
}

// A cover-sized decode (1/8 scale) of a progressive JPEG goes through the
// DC-only stream and must match the 8x8 block means of a full decode.
void CheckProgressiveDcOnlyCover(const std::vector<unsigned char> &progressive) {
  CbzDecodedPage full;
  buffer_calls = 0;
  test::ExpectTrue("full-size progressive decode",
                   DecodeCbzPageImage(progressive, 2, 128, 96, &full));
  test::ExpectEqU("full-size decode keeps the original stream only", buffer_calls, 1);
  test::ExpectEqU64("full-size decode reads every scan", buffer_bytes, progressive.size());
  test::ExpectEq("full-size width", full.source_bitmap.width, 128);
  test::ExpectEq("full-size height", full.source_bitmap.height, 96);

  CbzDecodedPage cover;
  buffer_calls = 0;
  test::ExpectTrue("cover-size progressive decode",
                   DecodeCbzPageImage(progressive, 2, 14, 10, &cover));
  test::ExpectEqU("cover decode switches to a second, reduced stream", buffer_calls, 2);
  test::ExpectTrue("cover decode reads fewer bytes", buffer_bytes < progressive.size());
  test::ExpectEq("cover keeps original width", cover.original_width, 128);
  test::ExpectEq("cover keeps original height", cover.original_height, 96);
  test::ExpectEq("cover bitmap is the 1/8 DC image width", cover.source_bitmap.width, 16);
  test::ExpectEq("cover bitmap is the 1/8 DC image height", cover.source_bitmap.height, 12);

  int total_diff = 0;
  int max_diff = 0;
  for (int by = 0; by < 12; ++by) {
    for (int bx = 0; bx < 16; ++bx) {
      for (int c = 0; c < 3; ++c) {
        int sum = 0;
        for (int y = 0; y < 8; ++y)
          for (int x = 0; x < 8; ++x)
            sum += Rgb565Channel(full.source_bitmap.pixels[(by * 8 + y) * 128 + bx * 8 + x], c);
        const int diff = std::abs(sum / 64 - Rgb565Channel(cover.source_bitmap.pixels[by * 16 + bx], c));
        total_diff += diff;
        max_diff = std::max(max_diff, diff);
      }
    }
  }
  std::printf("  DC-only cover vs full block means (6-bit): avg=%d/1000 max=%d\n",
              total_diff * 1000 / (12 * 16 * 3), max_diff);
  test::ExpectLt("DC-only cover tracks the full image", total_diff / (12 * 16 * 3), 3);
  test::ExpectLt("no DC-only cover pixel drifts far", max_diff, 12);
}

// 8x8 baseline Adobe CMYK JPEG, all pixels 100% cyan (stored inverted). Every
// block has only a DC value: quantiser 8, so DC = sample - 128.
std::vector<unsigned char> CyanCmykJpeg() {
  std::vector<unsigned char> j = {0xFF, 0xD8, 0xFF, 0xEE, 0, 14, 'A', 'd', 'o',
                                  'b', 'e', 0, 100, 0, 0, 0, 0, 0,
                                  0xFF, 0xDB, 0, 67, 0};
  j.insert(j.end(), 64, 8);
  const unsigned char rest[] = {
      0xFF, 0xC0, 0, 20, 8, 0, 8, 0, 8, 4, 1, 0x11, 0, 2, 0x11, 0, 3, 0x11, 0,
      4, 0x11, 0,
      // DC table: '0' -> 8 bits follow, '10' -> 7 bits follow.
      0xFF, 0xC4, 0, 21, 0x00, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 7,
      // AC table: '0' -> end of block.
      0xFF, 0xC4, 0, 20, 0x10, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
      0xFF, 0xDA, 0, 14, 4, 1, 0, 2, 0, 3, 0, 4, 0, 0, 63, 0,
      // C = 0, then M = Y = K = 255.
      0x3F, 0xAF, 0xEB, 0xFA, 0xFE, 0xFF, 0xD9};
  j.insert(j.end(), rest, rest + sizeof(rest));
  return j;
}

void CheckCmykJpeg() {
  std::vector<unsigned char> cmyk = CyanCmykJpeg();
  CbzDecodedPage page;
  DecodeAndCheckInput(cmyk, true, &page);
  const uint16_t pixel = page.source_bitmap.pixels[27];
  test::ExpectLt("CMYK cyan has little red", Rgb565Channel(pixel, 0), 16);
  test::ExpectTrue("CMYK cyan keeps green", Rgb565Channel(pixel, 1) > 32);
  test::ExpectTrue("CMYK cyan keeps blue", Rgb565Channel(pixel, 2) > 48);
}

int main(int argc, char **argv) {
  test::ExpectEq("PNG, JPEG and progressive JPEG fixture paths supplied", argc, 4);
  std::vector<unsigned char> png = ReadFile(argv[1]);
  std::vector<unsigned char> jpeg = ReadFile(argv[2]);
  CheckProgressiveDcOnlyCover(ReadFile(argv[3]));
  CheckCmykJpeg();
  CbzDecodedPage page;
  DecodeAndCheckInput(png, true, &page);
  for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
    const uint16_t expected = (uint16_t)((x * 4 << 11) | (y * 8 << 5) | 20);
    test::ExpectEq("real MuPDF PNG RGB565 pixel", page.source_bitmap.pixels[y * 8 + x], expected);
  }
  std::vector<std::vector<unsigned char>> invalids = {
      {}, std::vector<unsigned char>(12, 'x'),
      std::vector<unsigned char>(png.begin(), png.begin() + 8)};
  for (auto &invalid : invalids) {
    DecodeAndCheckInput(invalid, false, &page);
    DecodeAndCheckInput(png, true, &page);
  }
  for (int i = 0; i < 20; ++i) {
    // Each source is destroyed before inspecting the returned bitmap.
    {
      std::vector<unsigned char> entry = (i % 2) ? jpeg : png;
      DecodeAndCheckInput(entry, true, &page);
    }
    test::ExpectTrue("decoded bitmap survives source destruction", (page.source_bitmap.pixels[7] >> 11) >
                     (page.source_bitmap.pixels[0] >> 11) + 15);
    test::ExpectTrue("JPEG/PNG preserves vertical gradient", ((page.source_bitmap.pixels[56] >> 5) & 63) >
                     ((page.source_bitmap.pixels[0] >> 5) & 63) + 30);
  }
  fz_context *context = nullptr;
  context_drop_calls = teardown_errors = 0;
  for (int i = 0; i < 20; ++i) {
    const fz_context *previous = context;
    {
      std::vector<unsigned char> entry = (i % 2) ? jpeg : png;
      test::ExpectTrue("reader decodes with a persistent context",
          DecodeCbzPageImageWithContext(entry, 5, 240, 400, &page, &context));
      test::ExpectTrue("reader retains the same context", context && (!previous || context == previous));
    }
    test::ExpectTrue("reader pixels survive borrowed entry destruction",
        (page.source_bitmap.pixels[7] >> 11) > (page.source_bitmap.pixels[0] >> 11) + 15);
    std::vector<unsigned char> corrupt(12, 'x');
    test::ExpectTrue("reader handles corrupt input on the reused context",
        !DecodeCbzPageImageWithContext(corrupt, 5, 240, 400, &page, &context));
    test::ExpectEqU("reader does not destroy its context between pages", context_drop_calls, 0);
  }
  bool accept = true;
  const raster_image::Rgb8Sink sink = {&accept, AcceptDecodedSamples};
  assert(DecodeCbzPageImageWithContext(png, 5, 240, 400, &page, &context, &sink));
  assert(page.source_bitmap.width == 8 && page.source_bitmap.height == 8);
  assert(page.source_bitmap.pixels.empty() && "accepted GPU source needs no full RGB565 bitmap");
  accept = false;
  assert(DecodeCbzPageImageWithContext(png, 5, 240, 400, &page, &context, &sink));
  assert(page.source_bitmap.pixels.size() == 64 && "rejected upload converts the still-live pixmap");
  ResetCbzDecodeContext(&context);
  test::ExpectTrue("reader clears its context on close", !context);
  test::ExpectEqU("reader destroys the context once on close", context_drop_calls, 1);
  test::ExpectEqU("reader consumes errors before final context teardown", teardown_errors, 0);
  puts("PASS: real MuPDF CBZ borrowed input, pixels, errors and repeated cleanup");
}
