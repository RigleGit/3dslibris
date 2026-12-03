#include "formats/pdf/pdf_cover_utils.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "formats/mupdf/mupdf_common.h"

// Platform stubs: the real ones live in mupdf_common.cpp, which pulls in the app.
static void NoLock(void *, int) {}
fz_locks_context g_mupdf_locks_ctx = {NULL, NoLock, NoLock};
u16 g_gray_to_rgb565[256];
void InitMuPdfLocks() {}
void EnsureGrayLut() {}

static std::string g_dir;

static void TestBoxFilterCheckerboard() {
  const int w = 64, h = 64;
  std::vector<uint16_t> src(w * h);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      src[y * w + x] = ((x + y) & 1) ? 0xFFFF : 0x0000;
  std::vector<uint16_t> dst(8 * 8);
  assert(pdf_cover::BoxDownscaleRgb565(src.data(), w, h, dst.data(), 8, 8));
  for (size_t i = 0; i < dst.size(); i++) {
    const int r = (dst[i] >> 11) & 31, g = (dst[i] >> 5) & 63, b = dst[i] & 31;
    assert(r >= 15 && r <= 16 && b >= 15 && b <= 16 && g >= 31 && g <= 32);
  }
  // Non-integer ratio (7x7 -> 3x3) of a flat colour stays that colour.
  std::vector<uint16_t> flat(49, 0x1234), out(9);
  assert(pdf_cover::BoxDownscaleRgb565(flat.data(), 7, 7, out.data(), 3, 3));
  for (size_t i = 0; i < out.size(); i++) {
    assert(std::abs(((out[i] >> 11) & 31) - ((0x1234 >> 11) & 31)) <= 1);
    assert(std::abs(((out[i] >> 5) & 63) - ((0x1234 >> 5) & 63)) <= 1);
  }
  assert(!pdf_cover::BoxDownscaleRgb565(NULL, 1, 1, dst.data(), 1, 1));
  puts("box filter ok");
}

static void TestScale() {
  assert(pdf_cover::ComputeCoverRenderScale(0, 10) == 0.0f);
  assert(pdf_cover::ComputeCoverRenderScale(10, -1) == 0.0f);
  for (float side : {3.0f, 595.0f, 2384.0f, 14400.0f, 1e7f}) {
    float s = pdf_cover::ComputeCoverRenderScale(side, side * 1.414f);
    assert(s > 0.0f);
    assert(side * s <= 170.5f && side * 1.414f * s <= 230.5f);
  }
  // Small pages are not floored up to 0.25 but are supersampled 2x at most.
  assert(pdf_cover::ComputeCoverRenderScale(3, 5) <= 2.0f * 85.0f / 3.0f + 0.01f);
  puts("scale ok");
}

static void Check(const char *name, int want_rc, int max_w, int max_h,
                  double aspect) {
  std::vector<uint16_t> px;
  int w = 0, h = 0;
  const int rc = pdf_cover::RenderPdfCoverThumbnail(g_dir + "/" + name, &px, &w, &h);
  printf("%s rc=%d %dx%d peak=%zu\n", name, rc, w, h,
         pdf_cover::LastCoverPeakBytes());
  assert(rc == want_rc);
  assert(pdf_cover::LastCoverPeakBytes() <= pdf_cover::kCoverMemoryLimit);
  if (rc != 0)
    return;
  assert(w >= 1 && h >= 1 && w <= max_w && h <= max_h);
  assert(px.size() == (size_t)w * (size_t)h);
  if (aspect > 0.0)
    assert(std::fabs((double)w / h - aspect) < 0.03 * aspect + 0.02);
  // Page background is red with a blue centre; the middle pixel is blue-ish.
  const uint16_t mid = px[(size_t)(h / 2) * w + w / 2];
  assert((mid & 31) > 20 && ((mid >> 11) & 31) < 8);
  const uint16_t corner = px[0];
  assert(((corner >> 11) & 31) > 20 && (corner & 31) < 8);
}

int main(int argc, char **argv) {
  TestBoxFilterCheckerboard();
  TestScale();
  if (argc < 2) {
    puts("no fixture dir: skipping render cases");
    return 0;
  }
  g_dir = argv[1];
  Check("a4.pdf", 0, 85, 115, 595.0 / 842.0);
  Check("a0.pdf", 0, 85, 115, 2384.0 / 3370.0);
  Check("huge.pdf", 0, 85, 115, 1.0);
  Check("tiny.pdf", 0, 85, 115, 3.0 / 5.0);
  Check("encrypted.pdf", 3, 0, 0, 0);
  Check("missing.pdf", 4, 0, 0, 0);
  puts("PASS test_pdf_cover");
  return 0;
}
