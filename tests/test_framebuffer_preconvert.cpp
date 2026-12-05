// A screen cache converted ahead of time from the whole surface, swapped in
// and then updated with later damage, must equal what the blit would have
// produced converting at blit time, and must reach both framebuffer slots.
#include "ui/framebuffer_blit_utils.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace fb = framebuffer_blit_utils;

namespace {

uint32_t g_state = 0x9E3779B9u;
uint32_t Rand() {
  g_state ^= g_state << 13;
  g_state ^= g_state >> 17;
  g_state ^= g_state << 5;
  return g_state;
}
int RandRange(int lo, int hi) { return lo + (int)(Rand() % (uint32_t)(hi - lo + 1)); }

[[noreturn]] void Fail(const char *what, int orient, int fbh, size_t at) {
  fprintf(stderr, "FAIL %s orient=%d fbh=%d byte=%zu\n", what, orient, fbh, at);
  std::exit(1);
}

void FillSurface(std::vector<uint16_t> &px, int stride, int w, int h, int mode) {
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const uint32_t r = Rand();
      uint16_t v;
      switch (mode) {
      case 0: v = (uint16_t)r; break;
      case 1: v = (r % 3 == 0) ? 0xFFFF : (uint16_t)(r >> 8); break;
      case 2: v = (r & 1) ? 0xFFFF : 0x0000; break;
      default: v = (r % 8 == 0) ? (uint16_t)r : 0xFFFF; break;
      }
      px[(size_t)y * stride + x] = v;
    }
}

struct Screen {
  fb::FramebufferGeometry g;
  int lw, lh, stride;
  unsigned char orient;
  fb::PhysicalFramebufferSyncState sync;
  uint64_t gen;
  std::vector<uint8_t> cache;
  std::vector<uint8_t> slot[2];
  const uint8_t *cur;  // framebuffer currently being written
  int which;
};

// The cache/sync half of TextRenderer::BlitToFramebuffer for one screen.
void Present(Screen &s, const std::vector<uint16_t> &src, bool dirty,
             fb::DirtyRect &rect, bool preconverted) {
  if (dirty) {
    fb::ConvertDirtyScreenToCache(s.cache.data(), s.g, src.data(), s.stride,
                                  s.lw, s.lh, s.orient, rect, false,
                                  preconverted);
    s.gen++;
    fb::AccumulatePhysicalFramebufferDamage(&s.sync, rect, s.lw, s.lh,
                                            rect.valid);
  }
  uint8_t *dst = s.slot[s.which].data();
  const int slot = fb::ResolvePhysicalFramebufferSlot(&s.sync, dst);
  if (fb::NeedsPhysicalFramebufferCopy(s.sync, slot, s.gen)) {
    if (slot >= 0 && !s.sync.full_copy[slot] && s.sync.pending_rects[slot].valid)
      fb::CopyLogicalRectFromPhysicalBgr888(dst, s.cache.data(), s.g, s.lw,
                                            s.lh, s.orient,
                                            s.sync.pending_rects[slot]);
    else
      memcpy(dst, s.cache.data(), s.g.byte_size);
    fb::MarkPhysicalFramebufferCopied(&s.sync, slot, dst, s.gen);
  }
  rect.valid = false;
  s.which ^= 1;  // gfxSwapBuffers
}

void CheckSlotsMatchCache(const Screen &s, int shown, const char *what,
                          int orient) {
  // The slot just presented must show the cache exactly.
  if (s.slot[shown] != s.cache) {
    for (size_t i = 0; i < s.cache.size(); ++i)
      if (s.slot[shown][i] != s.cache[i])
        Fail(what, orient, s.g.phys_width, i);
  }
}

void RunScenario(int fbh, int orient, int mode, bool shrink) {
  Screen s;
  s.g = fb::MakeFramebufferGeometry(240, fbh);
  const bool landscape = orient == 2;
  s.lw = landscape ? fbh : 240;
  s.lh = landscape ? 240 : fbh;
  if (shrink) {
    s.lw -= 3;
    s.lh -= 5;
  }
  s.stride = 400;
  s.orient = (unsigned char)orient;
  s.gen = 1;
  s.cache.assign(s.g.byte_size, 0xFF);
  for (auto &v : s.slot) v.assign(s.g.byte_size, 0x11);
  s.which = 0;
  std::vector<uint16_t> surface((size_t)s.stride * 400, 0);
  std::vector<uint16_t> next(surface.size(), 0);
  fb::DirtyRect rect = fb::MakeDirtyRect(0, 0, s.lw, s.lh);

  // Page A, normal full blit.
  FillSurface(surface, s.stride, s.lw, s.lh, mode);
  int shown = s.which;
  Present(s, surface, true, rect, false);
  CheckSlotsMatchCache(s, shown, "first-present", orient);

  for (int turn = 0; turn < 6; ++turn) {
    const bool use_pre = (turn % 3) != 1;      // every third turn is a miss
    const bool hud_after = (turn % 2) == 0;    // damage drawn after install
    FillSurface(next, s.stride, s.lw, s.lh, (mode + turn) % 4);
    surface = next;  // the copy a hit makes into the real surface

    // Reference: what the cache must hold after this turn's drawing.
    std::vector<uint8_t> expected = s.cache;
    fb::DirtyRect full = fb::MakeDirtyRect(0, 0, s.lw, s.lh);
    fb::ConvertLogicalRgb565RectToPhysicalBgr888(expected.data(), s.g,
                                                 surface.data(), s.stride, s.lw,
                                                 s.lh, s.orient, full);
    fb::DirtyRect hud = fb::MakeDirtyRect(0, 0, 0, 0);
    if (hud_after) {
      const int x0 = RandRange(0, s.lw - 1), y0 = RandRange(0, s.lh - 1);
      hud = fb::MakeDirtyRect(x0, y0, std::min(s.lw, x0 + RandRange(1, 60)),
                              std::min(s.lh, y0 + RandRange(1, 30)));
      for (int y = hud.y0; y < hud.y1; ++y)
        for (int x = hud.x0; x < hud.x1; ++x)
          surface[(size_t)y * s.stride + x] = (Rand() % 4 == 0) ? 0xFFFF : (uint16_t)Rand();
      fb::ConvertLogicalRgb565RectToPhysicalBgr888(expected.data(), s.g,
                                                   surface.data(), s.stride,
                                                   s.lw, s.lh, s.orient, hud);
    }

    fb::DirtyRect cur;
    bool pre = false;
    if (use_pre) {
      // Idle: convert the spare surface; hit: install it as the cache.
      std::vector<uint8_t> spare(s.g.byte_size, 0xFF);
      fb::ConvertLogicalRgb565RectToPhysicalBgr888(spare.data(), s.g, next.data(),
                                                   s.stride, s.lw, s.lh,
                                                   s.orient, full);
      fb::AccumulatePhysicalFramebufferDamage(&s.sync, fb::DirtyRect(), s.lw,
                                              s.lh, false);
      s.cache.swap(spare);
      cur = fb::DirtyRect();  // valid=false, dirty set by the install
      pre = true;
    } else {
      cur = full;  // MarkScreenDirty on a normal draw
    }
    if (hud_after) {
      if (!cur.valid) cur = hud;
      else fb::ExpandDirtyRect(&cur, hud.x0, hud.y0, hud.x1, hud.y1, s.lw, s.lh);
    }
    shown = s.which;
    Present(s, surface, true, cur, pre);
    if (s.cache != expected)
      for (size_t i = 0; i < s.cache.size(); ++i)
        if (s.cache[i] != expected[i]) Fail("cache", orient, fbh, i);
    CheckSlotsMatchCache(s, shown, "turn-slot", orient);

    // Following frame: tiny damage only (HUD), the other framebuffer slot.
    fb::DirtyRect small = fb::MakeDirtyRect(1, 1, 9, 7);
    for (int y = 1; y < 7; ++y)
      for (int x = 1; x < 9; ++x) surface[(size_t)y * s.stride + x] = (uint16_t)Rand();
    shown = s.which;
    Present(s, surface, true, small, false);
    CheckSlotsMatchCache(s, shown, "hud-slot", orient);
    // And one frame with nothing dirty.
    shown = s.which;
    fb::DirtyRect none = fb::MakeDirtyRect(0, 0, 0, 0);
    Present(s, surface, false, none, false);
    CheckSlotsMatchCache(s, shown, "idle-slot", orient);
  }
}

} // namespace

int main() {
  int n = 0;
  for (int fbh : {400, 320})
    for (int orient = 0; orient < 3; ++orient)
      for (int mode = 0; mode < 4; ++mode)
        for (int shrink = 0; shrink < 2; ++shrink) {
          RunScenario(fbh, orient, mode, shrink != 0);
          ++n;
        }

  // A preconverted cache with no valid damage rect converts nothing; without
  // the flag the same state converts the whole surface.
  {
    fb::FramebufferGeometry g = fb::MakeFramebufferGeometry(240, 400);
    std::vector<uint16_t> src((size_t)400 * 400, 0x1234);
    std::vector<uint8_t> keep(g.byte_size, 0x77), conv(g.byte_size, 0x77);
    fb::DirtyRect none = fb::MakeDirtyRect(0, 0, 0, 0);
    fb::ConvertDirtyScreenToCache(keep.data(), g, src.data(), 400, 240, 400, 0,
                                  none, false, true);
    for (uint8_t b : keep) if (b != 0x77) Fail("preconverted-touched", 0, 400, 0);
    fb::ConvertDirtyScreenToCache(conv.data(), g, src.data(), 400, 240, 400, 0,
                                  none, false, false);
    if (conv[0] == 0x77) Fail("full-not-converted", 0, 400, 0);
    // Native wide surfaces never rely on a preconverted cache.
    std::vector<uint8_t> wide(g.byte_size, 0x77);
    fb::ConvertDirtyScreenToCache(wide.data(), g, src.data(), 400, 240, 400, 0,
                                  none, true, true);
    if (wide[0] == 0x77) Fail("wide-not-converted", 0, 400, 0);
  }
  printf("framebuffer preconvert: %d scenarios, caches and both framebuffer slots identical\n", n);
  return 0;
}
