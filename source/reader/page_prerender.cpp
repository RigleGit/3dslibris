/*
    3dslibris - page_prerender.cpp
    New 3DS reader module by Rigle.
*/

#include "reader/page_prerender.h"

#include <3ds.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "book/book.h"
#include "book/page.h"
#include "formats/common/cache_memory_utils.h"
#include "reader/page_prerender_policy.h"
#include "shared/app_flow_utils.h"
#include "shared/debug_log.h"
#include "shared/perf_turn.h"
#include "shared/text_token_constants.h"
#include "ui/framebuffer_blit_utils.h"
#include "ui/screen_constants.h"
#include "ui/text.h"

namespace page_prerender {
namespace {

enum Role { kRoleLeft, kRoleRight, kRoleOther };

// Idle conversion of a spare surface to the physical framebuffer layout.
enum PhysState { kPhysNone, kPhysPending, kPhysReady, kPhysFailed };

struct State {
  u16 *buf_left = nullptr;
  u16 *buf_right = nullptr;
  bool valid = false;
  Key key;
  // Text state the normal draw leaves behind (restored on use).
  Role end_screen = kRoleLeft;
  u16 end_pen_x = 0, end_pen_y = 0;
  bool end_linebegan = false, end_bold = false, end_italic = false;
  int new3ds = -1;
  // Converted caches of the two spare surfaces (0 = top/left, 1 = bottom/
  // right), installed in place of the screens' caches on a hit.
  std::vector<u8> phys[2];
  framebuffer_blit_utils::PreconvertedKey phys_key[2];
  PhysState phys_state[2] = {kPhysNone, kPhysNone};
#ifdef PRERENDER_VERIFY
  bool verify_pending = false;
  std::vector<Page::SelectableRenderEntry> verify_selectables;
#endif
};

State g;

bool IsNew3DS() {
  if (g.new3ds < 0) {
    bool n = false;
    APT_CheckNew3DS(&n);
    g.new3ds = n ? 1 : 0;
  }
  return g.new3ds == 1;
}

size_t SurfacePixels() { return (size_t)PAGE_HEIGHT * (size_t)PAGE_HEIGHT; }

bool HasInlineImages(const Page *page) {
  const u32 *b = page->buf;
  for (int i = 0; i < page->length; i++)
    if (b[i] == TEXT_IMAGE)
      return true;
  return false;
}

Key MakeKey(Book *book, Text *ts, int page_index) {
  Key k;
  memset(&k, 0, sizeof(k));
  Page *page = book->GetPage(page_index);
  k.book = book;
  k.page = page;
  k.buf = page ? page->buf : nullptr;
  k.length = page ? page->length : 0;
  k.page_index = page_index;
  k.page_count = (int)book->GetPageCount();
  k.layout_revision = book->GetLayoutRevision();
  k.font_revision = ts->GetFontRevision();
  k.pixel_size = ts->GetPixelSize();
  k.color_mode = ts->GetColorMode();
  k.orientation = book->GetOrientation();
  k.bookmarked = app_flow_utils::IsPageBookmarked(book->GetBookmarks(),
                                                  (unsigned short)page_index);
  k.focused_link = book->GetFocusedInlineLinkIndex();
  k.selectables = page ? (unsigned)page->GetRenderedSelectables().size() : 0;
  k.margin_left = ts->margin.left;
  k.margin_right = ts->margin.right;
  k.margin_top = ts->margin.top;
  k.margin_bottom = ts->margin.bottom;
  k.linespacing = ts->linespacing;
  k.fg_override = ts->usefgcolor ? 1 : 0;
  k.bg_override = ts->usebgcolor ? 1 : 0;
  k.fg_color = ts->usefgcolor ? ts->fgcolor : 0; // stale when not in use
  k.bg_rgb = !ts->usebgcolor ? 0u
             : ((unsigned)ts->bgcolor.r << 16) | ((unsigned)ts->bgcolor.g << 8) |
                   (unsigned)ts->bgcolor.b;
  return k;
}

Role RoleOf(const Text *ts, const u16 *s, const u16 *real_l, const u16 *real_r) {
  (void)ts;
  if (s == real_l) return kRoleLeft;
  if (s == real_r) return kRoleRight;
  return kRoleOther;
}

#ifndef PRERENDER_VERIFY
void CopyLogical(const u16 *src, u16 *dst, int w, int h, int stride) {
  for (int y = 0; y < h; y++)
    memcpy(dst + (size_t)y * stride, src + (size_t)y * stride,
           (size_t)w * sizeof(u16));
}
#endif

#ifdef PRERENDER_VERIFY
// Returns the number of differing pixels over the logical area.
unsigned CompareLogical(const u16 *a, const u16 *b, int w, int h, int stride,
                        int *fx, int *fy) {
  unsigned n = 0;
  for (int y = 0; y < h; y++) {
    const u16 *ra = a + (size_t)y * stride, *rb = b + (size_t)y * stride;
    if (memcmp(ra, rb, (size_t)w * sizeof(u16)) == 0)
      continue;
    for (int x = 0; x < w; x++)
      if (ra[x] != rb[x]) {
        if (n == 0) { *fx = x; *fy = y; }
        n++;
      }
  }
  return n;
}

bool SameSelectables(const std::vector<Page::SelectableRenderEntry> &a,
                     const std::vector<Page::SelectableRenderEntry> &b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); i++) {
    if (a[i].kind != b[i].kind || a[i].image_id != b[i].image_id ||
        a[i].token_offset != b[i].token_offset || a[i].href_id != b[i].href_id ||
        a[i].screen_index != b[i].screen_index ||
        a[i].bounds.x0 != b[i].bounds.x0 || a[i].bounds.y0 != b[i].bounds.y0 ||
        a[i].bounds.x1 != b[i].bounds.x1 || a[i].bounds.y1 != b[i].bounds.y1)
      return false;
  }
  return true;
}
#endif

} // namespace

void Invalidate() {
  g.valid = false;
  g.phys_state[0] = g.phys_state[1] = kPhysNone;
#ifdef PRERENDER_VERIFY
  g.verify_pending = false;
#endif
}

void Release() {
  Invalidate();
  free(g.buf_left);
  free(g.buf_right);
  g.buf_left = g.buf_right = nullptr;
  std::vector<u8>().swap(g.phys[0]);
  std::vector<u8>().swap(g.phys[1]);
}

bool Render(IStatusReporter *reporter, Book *book, Text *ts, int target) {
  if (!book || !ts || target < 0)
    return false;
  if (!Enabled(IsNew3DS(), (uint32_t)osGetMemRegionFree(MEMREGION_ALL))) {
    Release(); // low memory (or Old 3DS): give the surfaces back
    return false;
  }
  Invalidate();
  if (target >= (int)book->GetPageCount() || !book->IsReflowPageReady(target))
    return false;
  Page *page = book->GetPage(target);
  if (!page || !page->buf ||
      !Renderable(book->GetFocusedInlineLinkIndex(), HasInlineImages(page),
                  book->IsFixedLayout(), ts->IsWideTopScreenActive(),
                  page->length)) {
    DBG_LOGF(reporter, "PRERENDER page=%d skipped (not renderable)", target);
    return false;
  }
  if (!g.buf_left) {
    g.buf_left = (u16 *)malloc(SurfacePixels() * sizeof(u16));
    g.buf_right = (u16 *)malloc(SurfacePixels() * sizeof(u16));
    if (!g.buf_left || !g.buf_right) {
      Release();
      return false;
    }
  }

  // Everything the redirected draw can touch, saved to be restored exactly.
  u16 *const real_l = ts->screenleft, *const real_r = ts->screenright;
  u16 *const real_screen = ts->screen;
  const bool dl = ts->screenleft_dirty, dr = ts->screenright_dirty;
  const framebuffer_blit_utils::DirtyRect rl = ts->screenleft_dirty_rect;
  const framebuffer_blit_utils::DirtyRect rr = ts->screenright_dirty_rect;
  const bool linebegan = ts->linebegan, bold = ts->bold, italic = ts->italic;
  u16 pen_x, pen_y;
  ts->GetPen(pen_x, pen_y);

  Key key = MakeKey(book, ts, target);

#ifdef DSLIBRIS_PERF_TURN
  perf_turn::Counters saved_counters = perf_turn::C();
#endif
  const uint64_t begin = osGetTime();
  ts->screenleft = g.buf_left;
  ts->screenright = g.buf_right;
  ts->screen = g.buf_left;
  page->Draw(ts, nullptr, target);
  const Role end_role = RoleOf(ts, ts->screen, g.buf_left, g.buf_right);
  g.end_screen = end_role;
  ts->GetPen(g.end_pen_x, g.end_pen_y);
  g.end_linebegan = ts->linebegan;
  g.end_bold = ts->bold;
  g.end_italic = ts->italic;

  ts->screenleft = real_l;
  ts->screenright = real_r;
  ts->screen = real_screen;
  ts->screenleft_dirty = dl;
  ts->screenright_dirty = dr;
  ts->screenleft_dirty_rect = rl;
  ts->screenright_dirty_rect = rr;
  ts->linebegan = linebegan;
  ts->bold = bold;
  ts->italic = italic;
  ts->SetPen(pen_x, pen_y);
#ifdef DSLIBRIS_PERF_TURN
  perf_turn::C() = saved_counters;
#endif
  const unsigned long long ms = osGetTime() - begin;
  (void)ms;

  key.selectables = (unsigned)page->GetRenderedSelectables().size();
  g.key = key;
  g.valid = true;
  g.phys_state[0] = g.phys_state[1] = kPhysPending;
  DBG_LOGF(reporter, "PRERENDER page=%d rendered ms=%llu selectables=%u",
           target, ms, key.selectables);
  return true;
}

void ConvertStep(IStatusReporter *reporter, Text *ts) {
  if (!g.valid || !ts || !g.buf_left || !g.buf_right)
    return;
  // Runs on every idle frame, so it must not ask the kernel for free memory:
  // Render already did, and the probe below covers the allocation. One such
  // query ended in a kernel panic on a New 3DS left idle (issue #200).
  if (ts->IsWideTopScreenActive())
    return;
  for (int i = 0; i < 2; ++i) {
    if (g.phys_state[i] != kPhysPending)
      continue;
    const bool left = i == 0;
    // Vector allocation cannot fail gracefully without exceptions: probe first.
    const size_t need = (size_t)240 * 400 * 3;
    if (g.phys[i].size() < need && !cache_memory::ProbeAlloc(need + 4096)) {
      g.phys_state[i] = kPhysFailed;
      return;
    }
    const uint64_t begin = osGetTime();
    (void)begin; // only read by the debug log
    const bool ok = ts->PreconvertScreen(left, left ? g.buf_left : g.buf_right,
                                         g.phys[i], &g.phys_key[i]);
    g.phys_state[i] = ok ? kPhysReady : kPhysFailed;
    DBG_LOGF(reporter, "PRERENDER convert screen=%c ok=%d ms=%llu",
             left ? 'L' : 'R', ok ? 1 : 0,
             (unsigned long long)(osGetTime() - begin));
    return; // one screen per idle step
  }
}

bool TryUse(Book *book, Text *ts) {
  if (!g.valid || !book || !ts)
    return false;
  if (book->IsFixedLayout() || ts->IsWideTopScreenActive() ||
      book->HasPendingReflowNavigation()) {
    return false;
  }
  const int pos = book->GetPosition();
  if (!book->IsReflowPageReady(pos))
    return false;
  if (pos != g.key.page_index)
    return false; // other page (e.g. a backward turn): keep it for later
  const Key now = MakeKey(book, ts, pos);
  const unsigned diff = Diff(now, g.key);
  if (diff != 0) {
    DBG_LOGF(ts->GetReporter(), "PRERENDER miss pos=%d diff=0x%x", pos, diff);
    Invalidate();
    return false;
  }
  Page *page = book->GetPage(pos);
  if (!page || !g.buf_left || !g.buf_right)
    return false;
#ifdef PRERENDER_VERIFY
  g.verify_pending = true;
  g.verify_selectables = page->GetRenderedSelectables();
  return false; // the normal draw runs; AfterNormalDraw compares
#else
  PERF_TURN_COUNT(draws);
  PERF_TURN_SCOPE(kDraw);
  const int stride = ts->BufferStride();
  CopyLogical(g.buf_left, ts->screenleft, ts->LogicalWidthFor(true),
              ts->LogicalHeightFor(true), stride);
  CopyLogical(g.buf_right, ts->screenright, ts->LogicalWidthFor(false),
              ts->LogicalHeightFor(false), stride);
  // Same dirty marking BeginDrawing performs for a normal page draw. A screen
  // whose spare surface was already converted takes that conversion as its
  // cache instead (it marks the screen dirty itself); the blit then only
  // converts damage drawn after this point.
  const bool pre_left =
      g.phys_state[0] == kPhysReady &&
      ts->InstallPreconvertedScreen(true, g.phys[0], g.phys_key[0]);
  const bool pre_right =
      g.phys_state[1] == kPhysReady &&
      ts->InstallPreconvertedScreen(false, g.phys[1], g.phys_key[1]);
  if (!pre_left)
    ts->MarkScreenDirty(ts->screenleft);
  if (!pre_right)
    ts->MarkScreenDirty(ts->screenright);
  ts->screen = g.end_screen == kRoleLeft    ? ts->screenleft
               : g.end_screen == kRoleRight ? ts->screenright
                                            : ts->screen;
  ts->linebegan = g.end_linebegan;
  ts->bold = g.end_bold;
  ts->italic = g.end_italic;
  ts->SetPen(g.end_pen_x, g.end_pen_y);
  Invalidate();
  book->TrimReflowPageCache();
  DBG_LOGF(ts->GetReporter(), "PRERENDER hit pos=%d preconv=%d%d", pos,
           pre_left ? 1 : 0, pre_right ? 1 : 0);
  return true;
#endif
}

void AfterNormalDraw(Book *book, Text *ts) {
#ifdef PRERENDER_VERIFY
  if (!g.verify_pending || !book || !ts)
    return;
  g.verify_pending = false;
  const int stride = ts->BufferStride();
  int lx = -1, ly = -1, rx = -1, ry = -1;
  const unsigned dl = CompareLogical(g.buf_left, ts->screenleft,
                                     ts->LogicalWidthFor(true),
                                     ts->LogicalHeightFor(true), stride, &lx, &ly);
  const unsigned dr = CompareLogical(g.buf_right, ts->screenright,
                                     ts->LogicalWidthFor(false),
                                     ts->LogicalHeightFor(false), stride, &rx, &ry);
  Page *page = book->GetPage(book->GetPosition());
  const bool sel_ok = page && SameSelectables(g.verify_selectables,
                                              page->GetRenderedSelectables());
  u16 px, py;
  ts->GetPen(px, py);
  const bool state_ok = ts->linebegan == g.end_linebegan &&
                        ts->bold == g.end_bold && ts->italic == g.end_italic &&
                        px == g.end_pen_x && py == g.end_pen_y &&
                        RoleOf(ts, ts->screen, ts->screenleft,
                               ts->screenright) == g.end_screen;
  if (dl == 0 && dr == 0 && sel_ok && state_ok)
    DBG_LOGF(ts->GetReporter(), "PRERENDER verify ok pos=%d",
             book->GetPosition());
  else
    DBG_LOGF(ts->GetReporter(),
             "PRERENDER verify mismatch pos=%d left=%u@(%d,%d) right=%u@(%d,%d) "
             "selectables=%d state=%d",
             book->GetPosition(), dl, lx, ly, dr, rx, ry, sel_ok ? 1 : 0,
             state_ok ? 1 : 0);
  for (int i = 0; i < 2; ++i) {
    if (g.phys_state[i] != kPhysReady)
      continue;
    std::vector<u8> expected;
    framebuffer_blit_utils::PreconvertedKey ek;
    const bool ok = ts->PreconvertScreen(
        i == 0, i == 0 ? ts->screenleft : ts->screenright, expected, &ek);
    const bool same = ok && expected == g.phys[i] &&
                      framebuffer_blit_utils::SamePreconvertedKey(ek, g.phys_key[i]);
    DBG_LOGF(ts->GetReporter(), "PRERENDER verify phys screen=%c %s",
             i == 0 ? 'L' : 'R', same ? "ok" : "mismatch");
  }
  g.verify_selectables.clear();
  Invalidate();
#else
  (void)book;
  (void)ts;
#endif
}

} // namespace page_prerender
