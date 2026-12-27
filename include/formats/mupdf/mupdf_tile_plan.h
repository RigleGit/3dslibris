#pragma once
// What the zoomed PDF mosaic renders, keeps, frees and draws. Plain functions
// on the mosaic's own data; MuPDF, the GPU and the clock stay in
// mupdf_mosaic.cpp.
#include "formats/common/pdf_view_utils.h"
#include "formats/mupdf/mupdf_mosaic.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace mupdf_tile_plan {

using fixed_layout_mosaic::Range;
using mupdf_mosaic::Mosaic;
using mupdf_mosaic::Tile;

inline size_t BudgetBytes(bool new3ds) {
  return new3ds ? 6u * 1024u * 1024u : 3584u * 1024u; // 48 / 28 full tiles
}

// Whether a page of width x height device pixels, at `zoom`, is drawn by tiles.
inline bool UsesTiles(float zoom, float width, float height, bool new3ds) {
  if (zoom <= 2.0f)
    return false;
  const double full_pixels = std::ceil(width + 1.0f) * std::ceil(height + 1.0f);
  // New3DS keeps a page that fits its 4M-sample budget as one resident raster.
  if (new3ds && full_pixels <= 4.0 * 1024.0 * 1024.0)
    return false;
  fixed_layout_mosaic::Grid grid;
  return fixed_layout_mosaic::MakeGrid(width, height, &grid);
}

// Starts a new epoch when the page is to be sampled differently. False: no grid
// for that size.
inline bool UpdateGeometry(Mosaic &m, int page, int zoom, float scale,
                           float page_w, float page_h, float dx, float dy) {
  if (m.page != page) {
    m.Clear();
    m.page = page;
  }
  if (m.dx != dx || m.dy != dy) {
    // Wide toggled: tiles at the other density are useless.
    m.tiles.clear();
    m.bytes = 0;
  }
  if (m.zoom != zoom || std::fabs(m.scale - scale) > 1e-6f ||
      m.page_w != page_w || m.page_h != page_h || m.dx != dx || m.dy != dy) {
    fixed_layout_mosaic::Grid grid;
    if (!fixed_layout_mosaic::MakeGrid(page_w * scale * dx,
                                       page_h * scale * dy, &grid))
      return false;
    ++m.epoch;
    m.zoom = zoom;
    m.scale = scale;
    m.dx = dx;
    m.dy = dy;
    m.page_w = page_w;
    m.page_h = page_h;
    m.grid = grid;
  }
  return true;
}

inline const Tile *Find(const Mosaic &m, int epoch, int col, int row) {
  for (size_t i = 0; i < m.tiles.size(); ++i)
    if (m.tiles[i].epoch == epoch && m.tiles[i].col == col &&
        m.tiles[i].row == row)
      return &m.tiles[i];
  return NULL;
}

// Tiles of the current epoch that `range` still lacks.
inline int Missing(const Mosaic &m, const Range &range) {
  int n = 0;
  for (int row = range.r0; row < range.r1; ++row)
    for (int col = range.c0; col < range.c1; ++col)
      if (!Find(m, m.epoch, col, row))
        ++n;
  return n;
}

// Marks the current tiles inside `range` as just used.
inline void Touch(Mosaic &m, const Range &range) {
  for (size_t i = 0; i < m.tiles.size(); ++i)
    if (m.tiles[i].epoch == m.epoch &&
        range.Contains(m.tiles[i].col, m.tiles[i].row))
      m.tiles[i].stamp = ++m.clock;
}

// Do the tiles of the newest superseded epoch span the whole viewport?
inline bool StaleCovers(const Mosaic &m,
                        const pdf_view_utils::NormalizedRect &vp) {
  const Tile *newest = NULL;
  for (size_t i = 0; i < m.tiles.size(); ++i)
    if (m.tiles[i].epoch != m.epoch &&
        (!newest || m.tiles[i].epoch > newest->epoch))
      newest = &m.tiles[i];
  if (!newest)
    return false;
  fixed_layout_mosaic::Grid g;
  if (!fixed_layout_mosaic::MakeGrid(newest->page_w_px, newest->page_h_px, &g))
    return false;
  const Range r = fixed_layout_mosaic::TilesFor(
      g, vp.left * newest->page_w_px, vp.top * newest->page_h_px,
      (vp.left + vp.width) * newest->page_w_px,
      (vp.top + vp.height) * newest->page_h_px, 0);
  if (r.Empty())
    return false;
  for (int row = r.r0; row < r.r1; ++row)
    for (int col = r.c0; col < r.c1; ++col)
      if (!Find(m, newest->epoch, col, row))
        return false;
  return true;
}

inline void Evict(Mosaic &m, size_t index) {
  m.bytes -= m.tiles[index].bytes;
  m.tiles.erase(m.tiles.begin() + index);
}

inline void DropStale(Mosaic &m) {
  for (size_t i = m.tiles.size(); i > 0; --i)
    if (m.tiles[i - 1].epoch != m.epoch)
      Evict(m, i - 1);
}

// Frees one tile that `keep` does not need. False when there is none.
inline bool EvictOne(Mosaic &m, const Range &keep, float cxt, float cyt) {
  std::vector<fixed_layout_mosaic::Entry> entries;
  for (size_t i = 0; i < m.tiles.size(); ++i) {
    const fixed_layout_mosaic::Entry e = {m.tiles[i].col, m.tiles[i].row,
                                          m.tiles[i].epoch, m.tiles[i].stamp,
                                          m.tiles[i].bytes};
    entries.push_back(e);
  }
  const int victim =
      fixed_layout_mosaic::PickVictim(entries, m.epoch, keep, cxt, cyt);
  if (victim < 0)
    return false;
  Evict(m, (size_t)victim);
  return true;
}

struct Pass {
  int visible_missing, ring_missing;
  bool render;    // this draw renders tiles
  bool want_ring; // the margin around the view too
};

// What one draw owes. `idle`: released by the idle pump.
inline Pass PlanPass(const Mosaic &m, const Range &visible, const Range &ring,
                     bool idle, bool sharp_waits, bool stale_covers) {
  Pass pass;
  pass.visible_missing = Missing(m, visible);
  pass.ring_missing = Missing(m, ring);
  // Zoom changed and the old tiles still span the view: keep presenting them
  // scaled until the idle pump releases the sharp tiles.
  const bool defer =
      sharp_waits && pass.visible_missing > 0 && stale_covers;
  pass.want_ring = idle && pass.ring_missing > 0;
  pass.render = !defer && (pass.visible_missing > 0 || pass.want_ring);
  return pass;
}

// What the idle pump still has to do after a pass.
inline void FinishPass(Mosaic &m, int visible_left, int ring_left,
                       bool attempted, int rendered) {
  m.pending = visible_left > 0 || ring_left > 0;
  m.visible_pending = visible_left > 0;
  // A pass that tried and produced nothing is stuck (budget, memory): do not
  // keep the idle pump spinning on it.
  if (attempted && rendered == 0)
    m.pending = m.visible_pending = false;
}

inline void BuildDraws(const Mosaic &m,
                       const pdf_view_utils::NormalizedRect &vp,
                       const pdf_view_utils::PreviewLayout &dest,
                       bool include_stale,
                       std::vector<fixed_layout_gpu::TileDraw> *out) {
  std::vector<const Tile *> order;
  for (size_t i = 0; i < m.tiles.size(); ++i)
    if (include_stale || m.tiles[i].epoch == m.epoch)
      order.push_back(&m.tiles[i]);
  // Oldest (blurriest) first so sharper tiles draw over them.
  std::stable_sort(order.begin(), order.end(),
                   [](const Tile *a, const Tile *b) { return a->epoch < b->epoch; });
  for (size_t i = 0; i < order.size(); ++i) {
    const Tile &t = *order[i];
    fixed_layout_mosaic::Quad q;
    if (!fixed_layout_mosaic::MakeQuad(
            t.interior, t.tex_w, t.tex_h, vp.left * t.page_w_px,
            vp.top * t.page_h_px, (vp.left + vp.width) * t.page_w_px,
            (vp.top + vp.height) * t.page_h_px, (float)dest.x, (float)dest.y,
            (float)dest.width, (float)dest.height, &q))
      continue;
    const fixed_layout_gpu::TileDraw d = {&t.texture, t.interior.w, t.interior.h,
                                          q.x, q.y, q.w, q.h,
                                          q.u0, q.v0, q.u1, q.v1};
    out->push_back(d);
  }
}

} // namespace mupdf_tile_plan
