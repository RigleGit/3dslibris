/*
    3dslibris - glyph_prewarm.cpp
    New 3DS reader module by Rigle.
*/

#include "reader/glyph_prewarm.h"

#include <3ds.h>

#include "book/book.h"
#include "formats/common/reflow_block_cache.h"
#include "reader/page_prerender.h"
#include "shared/debug_log.h"
#include "shared/perf_turn.h"
#include "ui/text.h"

GlyphPrewarm::GlyphPrewarm()
    : key_(), have_key_(false), dir_(1), last_activity_ms_(0), running_(false),
      done_(false), warm_complete_(false), prerender_tried_(false), target_(-1), elapsed_ms_(0) {}

void GlyphPrewarm::Reset() {
  have_key_ = false;
  running_ = false;
  done_ = false;
  warm_complete_ = prerender_tried_ = false;
  dir_ = 1;
  // Book closed, mode left, suspend or fixed layout: give the surfaces back.
  page_prerender::Release();
}

void GlyphPrewarm::Tick(IStatusReporter *reporter, Book *book, Text *ts,
                        uint64_t now_ms, bool active, bool blocked) {
  if (!book || !ts || book->IsFixedLayout() || book->GetPageCount() == 0) {
    Reset();
    return;
  }
  Key k;
  k.book = book;
  k.layout_revision = book->GetLayoutRevision();
  k.font_revision = ts->GetFontRevision();
  k.position = book->GetPosition();
  k.orientation = book->GetOrientation();
  k.color_mode = ts->GetColorMode();
  k.pixel_size = ts->GetPixelSize();

  bool restart = !have_key_ || active;
  if (have_key_ && !restart) {
    if (k.book != key_.book || k.layout_revision != key_.layout_revision ||
        k.font_revision != key_.font_revision ||
        k.orientation != key_.orientation || k.color_mode != key_.color_mode ||
        k.pixel_size != key_.pixel_size)
      restart = true;
  }
  if (have_key_ && (k.book != key_.book))
    dir_ = 1;
  else if (have_key_ && k.position != key_.position) {
    dir_ = glyph_prewarm::DirectionAfterMove(key_.position, k.position);
    restart = true;
  }
  if (restart) {
    key_ = k;
    have_key_ = true;
    last_activity_ms_ = now_ms;
    running_ = false;
    done_ = false;
    warm_complete_ = prerender_tried_ = false;
    return;
  }
  if (blocked || !glyph_prewarm::IsIdle(now_ms, last_activity_ms_))
    return;
  if (done_) {
    if (warm_complete_ && !prerender_tried_) {
      prerender_tried_ = true;
      page_prerender::Render(reporter, book, ts, target_);
    } else if (prerender_tried_) {
      page_prerender::ConvertStep(reporter, ts);
    }
    return;
  }

  if (!running_) {
    target_ = glyph_prewarm::TargetPage(k.position, dir_,
                                        (int)book->GetPageCount());
    // The page's decode blocks are loaded one per iteration (the read a turn
    // would do anyway) while idle; anything that does not fit the budget or
    // fails is skipped and left to the real turn.
    const reflow_block_cache::Prefetch pf =
        target_ < 0 ? reflow_block_cache::PrefetchNone
                    : book->PrefetchReflowPage((unsigned)target_);
    if (pf == reflow_block_cache::PrefetchWorking)
      return;
    if (pf != reflow_block_cache::PrefetchReady) {
      DBG_LOGF(reporter, "PREWARM page=%d dir=%d skipped (not resident)",
               target_, dir_);
      done_ = true;
      return;
    }
    cursor_ = Page::GlyphWarmCursor();
    elapsed_ms_ = 0;
    running_ = true;
  } else if (!book->IsReflowPageReady((unsigned)target_)) {
    done_ = true;
    running_ = false;
    return;
  }

  Page *page = book->GetPage(target_);
  if (!page) {
    done_ = true;
    running_ = false;
    return;
  }
#ifdef DSLIBRIS_PERF_TURN
  perf_turn::Counters saved = perf_turn::C();
#endif
  const uint64_t begin = osGetTime();
  const Page::GlyphWarmStatus status = page->WarmGlyphs(
      ts, &cursor_, begin + glyph_prewarm::kSliceMs,
      glyph_prewarm::kMaxNewGlyphs);
  elapsed_ms_ += osGetTime() - begin;
#ifdef DSLIBRIS_PERF_TURN
  // Keep the per-turn counters describing turns only.
  perf_turn::C() = saved;
#endif
  if (status != Page::WARM_MORE) {
    done_ = true;
    running_ = false;
    warm_complete_ = status == Page::WARM_DONE;
    DBG_LOGF(reporter,
             "PREWARM page=%d dir=%d glyph_calls=%u new=%u ms=%llu %s",
             target_, dir_, cursor_.glyph_calls, cursor_.new_glyphs,
             (unsigned long long)elapsed_ms_,
             status == Page::WARM_DONE ? "done" : "aborted");
  }
}
