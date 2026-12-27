// The PDF mosaic and raster decisions on hand-built data.
#include "3ds/types.h"
#include "formats/mupdf/mupdf_raster_plan.h"
#include "formats/mupdf/mupdf_tile_plan.h"
#include "test_assert.h"

#include <utility>

using namespace mupdf_tile_plan;

static void Add(Mosaic &m, int epoch, int col, int row, size_t bytes = 10) {
  m.tiles.emplace_back();
  Tile &t = m.tiles.back();
  t.epoch = epoch;
  t.col = col;
  t.row = row;
  t.bytes = bytes;
  t.page_w_px = t.page_h_px = 508; // 2x2 tiles
  t.stamp = ++m.clock;
  m.bytes += bytes;
}

static void TestPassPlan() {
  Mosaic m;
  m.epoch = 2;
  Add(m, 2, 0, 0);
  const Range visible = {0, 0, 2, 1}, ring = {0, 0, 2, 2};
  Pass p = PlanPass(m, visible, ring, false, false, false);
  test::ExpectTrue("a missing visible tile is rendered",
                   p.render && !p.want_ring && p.visible_missing == 1 &&
                       p.ring_missing == 3);
  test::ExpectTrue("unless old tiles cover while zooming settles",
                   !PlanPass(m, visible, ring, false, true, true).render);
  test::ExpectTrue("with nothing to cover it, render now",
                   PlanPass(m, visible, ring, false, true, false).render);
  Add(m, 2, 1, 0);
  test::ExpectTrue("a complete view renders nothing",
                   !PlanPass(m, visible, ring, false, false, false).render);
  p = PlanPass(m, visible, ring, true, false, false);
  test::ExpectTrue("until idle asks for the margin", p.render && p.want_ring);
}

static void TestFinishPass() {
  Mosaic m;
  FinishPass(m, 1, 3, true, 1);
  test::ExpectTrue("visible work left", m.pending && m.visible_pending);
  FinishPass(m, 0, 3, false, 0);
  test::ExpectTrue("margin left", m.pending && !m.visible_pending);
  FinishPass(m, 1, 3, true, 0);
  test::ExpectTrue("a stuck pass stops the pump",
                   !m.pending && !m.visible_pending);
}

static void TestStaleAndEviction() {
  Mosaic m;
  m.epoch = 3;
  const pdf_view_utils::NormalizedRect left_half = {0, 0, 0.4f, 0.4f};
  const pdf_view_utils::NormalizedRect all = {0, 0, 1, 1};
  test::ExpectTrue("no old tiles", !StaleCovers(m, left_half));
  Add(m, 1, 0, 0);
  Add(m, 2, 0, 0);
  Add(m, 3, 1, 1);
  test::ExpectTrue("the newest old tiles cover their part",
                   StaleCovers(m, left_half) && !StaleCovers(m, all));
  const Range keep = {1, 1, 2, 2};
  test::ExpectTrue("oldest epoch goes first",
                   EvictOne(m, keep, 0, 0) && m.tiles[0].epoch == 2);
  test::ExpectTrue("then the next",
                   EvictOne(m, keep, 0, 0) && m.tiles[0].epoch == 3);
  test::ExpectTrue("a kept tile stays", !EvictOne(m, keep, 0, 0));
  test::ExpectEq("bytes follow", (int)m.bytes, 10);
  Add(m, 3, 0, 0);
  Add(m, 3, 5, 0);
  test::ExpectTrue("farthest from the view goes",
                   EvictOne(m, keep, 0, 0) && m.tiles.size() == 2);
  Add(m, 2, 0, 0);
  DropStale(m);
  test::ExpectEq("only the current epoch stays", (int)m.tiles.size(), 2);
  const uint32_t before = m.tiles[0].stamp;
  Touch(m, keep);
  test::ExpectTrue("used tiles are marked", m.tiles[0].stamp > before);
}

static void TestGeometry() {
  Mosaic m;
  test::ExpectTrue("new page",
                   UpdateGeometry(m, 0, 6, 1.0f, 600, 900, 1, 1) &&
                       m.epoch == 1 && m.grid.cols == 3 && m.grid.rows == 4);
  Add(m, 1, 0, 0);
  test::ExpectTrue("same view keeps the epoch",
                   UpdateGeometry(m, 0, 6, 1.0f, 600, 900, 1, 1) &&
                       m.epoch == 1);
  test::ExpectTrue("zoom starts an epoch and keeps the old tiles",
                   UpdateGeometry(m, 0, 5, 0.75f, 600, 900, 1, 1) &&
                       m.epoch == 2 && m.tiles.size() == 1);
  test::ExpectTrue("density drops them",
                   UpdateGeometry(m, 0, 5, 0.75f, 600, 900, 1, 2) &&
                       m.epoch == 3 && m.tiles.empty() && m.bytes == 0);
  Add(m, 3, 0, 0);
  test::ExpectTrue("so does another page",
                   UpdateGeometry(m, 1, 5, 0.75f, 600, 900, 1, 2) &&
                       m.tiles.empty() && m.page == 1);
  test::ExpectTrue("an absurd size has no grid",
                   !UpdateGeometry(m, 1, 5, 100.0f, 600, 900, 1, 1));
}

static void TestRasterRegion() {
  using namespace mupdf_raster_plan;
  const pdf_view_utils::NormalizedRect vp = {0.25f, 0.25f, 0.5f, 0.5f};
  auto whole = [&](float w, float h, float dy, bool new3ds, bool gesture,
                   float zoom) {
    const auto r = ChooseRegion(vp, w, h, 1, dy, new3ds, gesture, zoom);
    test::ExpectTrue("region contains the view",
                     Spans(r.left, r.top, r.width, r.height, vp));
    return r.width == 1 && r.height == 1;
  };
  test::ExpectTrue("2x page is kept whole", whole(480, 720, 1, false, false, 2));
  test::ExpectTrue("Old 3DS crops a higher zoom",
                   !whole(960, 1440, 1, false, false, 4));
  test::ExpectTrue("New 3DS keeps it whole", whole(960, 1440, 1, true, false, 4));
  test::ExpectTrue("until it passes the limit",
                   !whole(2000, 3000, 1, true, false, 4));
  test::ExpectTrue("wide samples count",
                   whole(700, 1400, 1, false, true, 4) &&
                       !whole(700, 1400, 2, false, true, 4));
  test::ExpectTrue("wide doubles the 400 px axis only",
                   WideDensity(true, 400) == 2 && WideDensity(true, 240) == 1 &&
                       WideDensity(false, 400) == 1);
}

int main() {
  TestPassPlan();
  TestFinishPass();
  TestStaleAndEviction();
  TestGeometry();
  TestRasterRegion();
  puts("PASS: PDF tile and raster plans");
}
