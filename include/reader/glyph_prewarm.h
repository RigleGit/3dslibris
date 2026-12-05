/*
    3dslibris - glyph_prewarm.h
    New 3DS reader module by Rigle.

    Summary:
    - Main-thread idle prewarm of the glyph cache for the next page in the
      reading direction, so the first visit of a page with unseen glyphs does
      not pay FreeType rasterisation during the page turn.
    - Time-sliced per main-loop iteration, resumable, restarts on any input,
      page/font/layout/orientation/theme change.
*/

#pragma once

#include <stdint.h>

#include "book/page.h"
#include "reader/glyph_prewarm_policy.h"

class Book;
class IStatusReporter;
class Text;



class GlyphPrewarm {
public:
  GlyphPrewarm();
  // Cancels any work in progress; the next idle period starts over.
  void Reset();
  // Called once per main-loop iteration in book mode. `active` is true while
  // any key/touch is down or held; `blocked` while other work is pending.
  void Tick(IStatusReporter *reporter, Book *book, Text *ts, uint64_t now_ms,
            bool active, bool blocked);

private:
  struct Key {
    const Book *book;
    unsigned layout_revision, font_revision;
    int position, orientation, color_mode;
    unsigned pixel_size;
  };
  Key key_;
  bool have_key_;
  int dir_;
  uint64_t last_activity_ms_;
  bool running_, done_;
  // Glyph walk reached the end of the page (not aborted): the idle step
  // after it is the page pre-render, attempted once per idle period.
  bool warm_complete_, prerender_tried_;
  int target_;
  uint64_t elapsed_ms_;
  Page::GlyphWarmCursor cursor_;
};
