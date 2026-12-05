#include "ui/sfnt_advance.h"
#include "test_assert.h"

#include <vector>

static std::vector<uint8_t> MakeHmtx(int n_long, int extra_lsb) {
  std::vector<uint8_t> v;
  for (int i = 0; i < n_long; ++i) {
    const int adv = 100 + i;
    v.push_back((uint8_t)(adv >> 8));
    v.push_back((uint8_t)adv);
    v.push_back(0);
    v.push_back(0);
  }
  for (int i = 0; i < extra_lsb; ++i) {
    v.push_back(0);
    v.push_back(0);
  }
  return v;
}

int main() {
  uint8_t hhea[36] = {};
  hhea[34] = 0xAD;
  hhea[35] = 0xF2; // 44530
  uint16_t n = 0;
  test::ExpectEq("hhea ok", sfnt_advance::ParseNumHMetrics(hhea, 36, &n), 1);
  test::ExpectEqU("numHMetrics", n, 0xADF2u);
  test::ExpectEq("hhea short", sfnt_advance::ParseNumHMetrics(hhea, 35, &n), 0);
  hhea[34] = hhea[35] = 0;
  test::ExpectEq("hhea zero", sfnt_advance::ParseNumHMetrics(hhea, 36, &n), 0);

  const std::vector<uint8_t> h = MakeHmtx(4, 3);
  uint16_t adv = 0;
  test::ExpectEq("lookup 0",
                 sfnt_advance::LookupAdvanceWidth(h.data(), h.size(), 4, 0, &adv), 1);
  test::ExpectEqU("adv0", adv, 100u);
  sfnt_advance::LookupAdvanceWidth(h.data(), h.size(), 4, 3, &adv);
  test::ExpectEqU("adv3", adv, 103u);
  // Tail rule: indices >= numberOfHMetrics use the last entry.
  sfnt_advance::LookupAdvanceWidth(h.data(), h.size(), 4, 4, &adv);
  test::ExpectEqU("adv tail", adv, 103u);
  sfnt_advance::LookupAdvanceWidth(h.data(), h.size(), 4, 50000, &adv);
  test::ExpectEqU("adv far tail", adv, 103u);
  test::ExpectEq("truncated",
                 sfnt_advance::LookupAdvanceWidth(h.data(), 15, 4, 0, &adv), 0);
  test::ExpectEq("null",
                 sfnt_advance::LookupAdvanceWidth(nullptr, 0, 4, 0, &adv), 0);

  // 2048 upem at 16 px: x_scale = 16*64/2048 in 16.16 -> (16<<6<<16)/2048
  const int32_t scale16 = (int32_t)(((int64_t)16 * 64 << 16) / 2048);
  test::ExpectEq("full em", sfnt_advance::ScaledAdvancePx(2048, scale16), 16);
  test::ExpectEq("half em", sfnt_advance::ScaledAdvancePx(1024, scale16), 8);
  // 1000/2048*16 = 7.8125 -> 8 ; 900 -> 7.03 -> 7 ; 960 -> 7.5 -> 8
  test::ExpectEq("round up", sfnt_advance::ScaledAdvancePx(1000, scale16), 8);
  test::ExpectEq("round down", sfnt_advance::ScaledAdvancePx(900, scale16), 7);
  test::ExpectEq("half rounds up", sfnt_advance::ScaledAdvancePx(960, scale16), 8);
  test::ExpectEq("zero", sfnt_advance::ScaledAdvancePx(0, scale16), 0);
  printf("test_sfnt_advance OK\n");
  return 0;
}
