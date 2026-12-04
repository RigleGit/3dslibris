#include "formats/common/jpeg_scan_utils.h"
#include "test_assert.h"

#include "stb_image.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

struct ScanInfo {
  int spectral_start;
  int approx_high;
};

std::vector<unsigned char> ReadFile(const std::string &path) {
  std::ifstream file(path.c_str(), std::ios::binary);
  test::ExpectTrue("JPEG fixture opens", file.good());
  return std::vector<unsigned char>((std::istreambuf_iterator<char>(file)),
                                    std::istreambuf_iterator<char>());
}

// Independent marker walk used only to inspect the produced stream.
std::vector<ScanInfo> ListScans(const std::vector<unsigned char> &jpeg) {
  std::vector<ScanInfo> scans;
  for (size_t i = 2; i + 3 < jpeg.size(); ++i) {
    if (jpeg[i] != 0xFF || jpeg[i + 1] != 0xDA)
      continue;
    const int ns = jpeg[i + 4];
    ScanInfo info;
    info.spectral_start = jpeg[i + 5 + 2 * ns];
    info.approx_high = jpeg[i + 7 + 2 * ns] >> 4;
    scans.push_back(info);
  }
  return scans;
}

struct Decoded {
  int width;
  int height;
  unsigned char *pixels;
  Decoded() : width(0), height(0), pixels(NULL) {}
  ~Decoded() {
    if (pixels)
      stbi_image_free(pixels);
  }
};

void Decode(const std::vector<unsigned char> &jpeg, Decoded *out) {
  int comps = 0;
  out->pixels = stbi_load_from_memory(jpeg.data(), (int)jpeg.size(),
                                      &out->width, &out->height, &comps, 3);
}

// Mean of each 8x8 block per channel: what a 1/8 DCT-scaled decode yields.
std::vector<int> BlockMeans(const Decoded &img) {
  std::vector<int> means;
  for (int by = 0; by + 8 <= img.height; by += 8) {
    for (int bx = 0; bx + 8 <= img.width; bx += 8) {
      for (int c = 0; c < 3; ++c) {
        int sum = 0;
        for (int y = 0; y < 8; ++y)
          for (int x = 0; x < 8; ++x)
            sum += img.pixels[((by + y) * img.width + bx + x) * 3 + c];
        means.push_back(sum / 64);
      }
    }
  }
  return means;
}

void CheckProgressiveFixture(const std::string &path, bool expect_dc_refinement) {
  const std::vector<unsigned char> full = ReadFile(path);
  std::vector<unsigned char> dc;
  test::ExpectTrue(("progressive fixture yields DC-only stream: " + path).c_str(),
                   jpeg_scan_utils::BuildProgressiveDcOnlyJpeg(full.data(), full.size(), &dc));
  test::ExpectTrue("DC-only stream is smaller", dc.size() < full.size());
  test::ExpectTrue("DC-only stream keeps SOI", dc.size() > 4 && dc[0] == 0xFF && dc[1] == 0xD8);
  test::ExpectTrue("DC-only stream ends with EOI",
                   dc[dc.size() - 2] == 0xFF && dc[dc.size() - 1] == 0xD9);

  const std::vector<ScanInfo> full_scans = ListScans(full);
  const std::vector<ScanInfo> dc_scans = ListScans(dc);
  int full_dc_scans = 0;
  for (size_t i = 0; i < full_scans.size(); ++i)
    if (full_scans[i].spectral_start == 0)
      ++full_dc_scans;
  test::ExpectEq("every DC scan is kept", (int)dc_scans.size(), full_dc_scans);
  bool saw_refinement = false;
  for (size_t i = 0; i < dc_scans.size(); ++i) {
    test::ExpectEq("no AC scan survives", dc_scans[i].spectral_start, 0);
    if (dc_scans[i].approx_high > 0)
      saw_refinement = true;
  }
  test::ExpectTrue("DC refinement scans are kept when present",
                   saw_refinement == expect_dc_refinement);

  std::vector<unsigned char> again;
  test::ExpectFalse("a DC-only stream has nothing left to drop",
                    jpeg_scan_utils::BuildProgressiveDcOnlyJpeg(dc.data(), dc.size(), &again));
  test::ExpectTrue("rejected input leaves output empty", again.empty());

  Decoded full_img;
  Decoded dc_img;
  Decode(full, &full_img);
  Decode(dc, &dc_img);
  test::ExpectNotNull("original decodes", full_img.pixels);
  test::ExpectNotNull("DC-only stream decodes", dc_img.pixels);
  test::ExpectEq("same width", dc_img.width, full_img.width);
  test::ExpectEq("same height", dc_img.height, full_img.height);

  const std::vector<int> full_means = BlockMeans(full_img);
  const std::vector<int> dc_means = BlockMeans(dc_img);
  int total_diff = 0;
  int max_diff = 0;
  for (size_t i = 0; i < full_means.size(); ++i) {
    const int diff = std::abs(full_means[i] - dc_means[i]);
    total_diff += diff;
    if (diff > max_diff)
      max_diff = diff;
  }
  const int mean_diff = total_diff / (int)full_means.size();
  std::printf("  %s: %zu -> %zu bytes, block mean diff avg=%d max=%d\n",
              path.c_str(), full.size(), dc.size(), mean_diff, max_diff);
  test::ExpectLt("DC-only block means track the full image", mean_diff, 6);
  test::ExpectLt("no DC-only block drifts far from the full image", max_diff, 48);
}

} // namespace

int main(int argc, char **argv) {
  test::ExpectEq("fixture directory supplied", argc, 2);
  const std::string dir = argv[1];

  CheckProgressiveFixture(dir + "/progressive-color.jpg", true);
  CheckProgressiveFixture(dir + "/progressive-gray.jpg", true);
  CheckProgressiveFixture(dir + "/progressive-444-restart.jpg", false);

  std::vector<unsigned char> out(3, 7);
  const std::vector<unsigned char> baseline = ReadFile(dir + "/baseline-color.jpg");
  test::ExpectFalse("baseline JPEG is left alone",
                    jpeg_scan_utils::BuildProgressiveDcOnlyJpeg(baseline.data(), baseline.size(), &out));
  test::ExpectTrue("baseline rejection clears output", out.empty());

  const std::vector<unsigned char> progressive = ReadFile(dir + "/progressive-color.jpg");
  test::ExpectFalse("null output is rejected",
                    jpeg_scan_utils::BuildProgressiveDcOnlyJpeg(progressive.data(), progressive.size(), NULL));
  test::ExpectFalse("null input is rejected",
                    jpeg_scan_utils::BuildProgressiveDcOnlyJpeg(NULL, 10, &out));
  const unsigned char garbage[] = {'P', 'K', 3, 4, 0, 0, 0, 0};
  test::ExpectFalse("non-JPEG data is rejected",
                    jpeg_scan_utils::BuildProgressiveDcOnlyJpeg(garbage, sizeof(garbage), &out));
  for (size_t cut = 0; cut < 400 && cut < progressive.size(); cut += 7) {
    // Headers cut short must fail cleanly, never read past the buffer.
    jpeg_scan_utils::BuildProgressiveDcOnlyJpeg(progressive.data(), cut, &out);
  }
  std::vector<unsigned char> bad_length = progressive;
  for (size_t i = 2; i + 3 < bad_length.size(); ++i) {
    if (bad_length[i] == 0xFF && bad_length[i + 1] == 0xC2) {
      bad_length[i + 2] = 0xFF; // SOF2 length past the end of the data
      break;
    }
  }
  test::ExpectFalse("segment length past the buffer is rejected",
                    jpeg_scan_utils::BuildProgressiveDcOnlyJpeg(bad_length.data(), bad_length.size(), &out));

  std::puts("PASS: progressive JPEG DC-only scan extraction");
  return 0;
}
