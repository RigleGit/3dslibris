/*
    3dslibris - perf_turn.h
    Debug-only per-frame phase timers for the reading loop.

    Summary:
    - Accumulates svcGetSystemTick() deltas per phase while a frame draws a
      page; the main loop emits one unbuffered "PERF_TURN" line per drawing
      frame and resets the counters.
    - Compiles to nothing unless DSLIBRIS_DEBUG is defined on the 3DS target (not in host tests).
*/

#pragma once

#if defined(DSLIBRIS_DEBUG) && defined(__3DS__)
#define DSLIBRIS_PERF_TURN 1

#include <3ds.h>

namespace perf_turn {

enum Slot {
  kHandle,   // HandleEventInBook (input + SetPosition + Draw + page request)
  kPump,     // PumpReaderPageCache (async page completion path)
  kSetPos,   // Book::SetPosition (includes synchronous cache page read)
  kDraw,     // Page::Draw total
  kBegin,    // DrawState::BeginDrawing (background/gradient fill of both screens)
  kTokens,   // DrawState::DrawTokens (layout walk + glyph fetch + blend)
  kHighNum,  // highlights + page number
  kTrim,     // Book::TrimReflowPageCache
  kGlyphMiss,// time inside FontManager::CacheGlyph (FT raster + copy)
  kStatus,   // App::UpdateStatus (HUD)
  kBlit,     // Text::BlitToFramebuffer
  kBlitConvBot, // blit: RGB565 -> physical BGR888 conversion, bottom screen
  kBlitCopyBot, // blit: cache -> gfx framebuffer copy, bottom screen
  kBlitConvTop,
  kBlitCopyTop,
  kFlush,    // gfxFlushBuffers
  kSwap,     // gfxSwapBuffers
  kSlots
};

struct Counters {
  u64 t[kSlots];
  unsigned draws, glyph_hit, glyph_miss, ft_loads;
  unsigned long long read_bytes, resident_bytes;
};

inline Counters &C() {
  static Counters c;
  return c;
}
inline u64 Now() { return svcGetSystemTick(); }

class Scope {
public:
  explicit Scope(Slot s) : slot_(s), begin_(Now()) {}
  ~Scope() { C().t[slot_] += Now() - begin_; }

private:
  Slot slot_;
  u64 begin_;
};

} // namespace perf_turn

#define PERF_TURN_CAT2(a, b) a##b
#define PERF_TURN_CAT(a, b) PERF_TURN_CAT2(a, b)
#define PERF_TURN_SCOPE(slot) \
  perf_turn::Scope PERF_TURN_CAT(perf_turn_scope_, __LINE__)(perf_turn::slot)
#define PERF_TURN_COUNT(field) (++perf_turn::C().field)
#define PERF_TURN_SCOPE_IF(expr) \
  perf_turn::Scope PERF_TURN_CAT(perf_turn_scope_, __LINE__)(expr)

#else

#define PERF_TURN_SCOPE(slot) ((void)0)
#define PERF_TURN_SCOPE_IF(expr) ((void)0)
#define PERF_TURN_COUNT(field) ((void)0)

#endif
