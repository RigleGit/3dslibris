#include "reader/page_prerender_policy.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#define EXPECT(cond)                                                          \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);     \
      std::exit(1);                                                           \
    }                                                                         \
  } while (0)

using namespace page_prerender;

static Key Base() {
  static int book, page;
  static unsigned buf[4];
  Key k;
  std::memset(&k, 0, sizeof(k));
  k.book = &book;
  k.page = &page;
  k.buf = buf;
  k.length = 100;
  k.page_index = 7;
  k.page_count = 200;
  k.layout_revision = 3;
  k.font_revision = 5;
  k.pixel_size = 12;
  k.color_mode = 0;
  k.orientation = 1;
  k.focused_link = -1;
  k.selectables = 2;
  k.margin_left = 4;
  k.margin_right = 4;
  k.margin_top = 8;
  k.margin_bottom = 8;
  k.linespacing = 1;
  return k;
}

int main() {
  // Memory policy: New 3DS with headroom only.
  EXPECT(Enabled(true, kMinFreeBytes));
  EXPECT(!Enabled(true, kMinFreeBytes - 1));
  EXPECT(!Enabled(false, 0xFFFFFFFFu));

  const Key a = Base();
  EXPECT(Equal(a, Base()));
  EXPECT(Diff(a, Base()) == 0);

  // Every field the draw reads invalidates, with its own bit.
  Key b;
  int other;
  b = a; b.book = &other;            EXPECT(Diff(a, b) == kDiffBook);
  b = a; b.page = &other;            EXPECT(Diff(a, b) == kDiffPage);
  b = a; b.buf = &other;             EXPECT(Diff(a, b) == kDiffBuf);
  b = a; b.length = 99;              EXPECT(Diff(a, b) == kDiffBuf);
  b = a; b.page_index = 8;           EXPECT(Diff(a, b) == kDiffIndex);
  b = a; b.page_count = 201;         EXPECT(Diff(a, b) == kDiffCount);
  b = a; b.layout_revision = 4;      EXPECT(Diff(a, b) == kDiffLayout);
  b = a; b.font_revision = 6;        EXPECT(Diff(a, b) == kDiffFont);
  b = a; b.pixel_size = 14;          EXPECT(Diff(a, b) == kDiffSize);
  b = a; b.color_mode = 2;           EXPECT(Diff(a, b) == kDiffColor);
  b = a; b.orientation = 2;          EXPECT(Diff(a, b) == kDiffOrient);
  b = a; b.bookmarked = 1;           EXPECT(Diff(a, b) == kDiffBookmark);
  b = a; b.focused_link = 0;         EXPECT(Diff(a, b) == kDiffFocus);
  b = a; b.selectables = 0;          EXPECT(Diff(a, b) == kDiffSelectables);
  b = a; b.margin_bottom = 20;       EXPECT(Diff(a, b) == kDiffMargins);
  b = a; b.margin_left = 0;          EXPECT(Diff(a, b) == kDiffMargins);
  b = a; b.linespacing = 2;          EXPECT(Diff(a, b) == kDiffTs);
  b = a; b.fg_override = 1;          EXPECT(Diff(a, b) == kDiffTs);
  b = a; b.bg_rgb = 1;               EXPECT(Diff(a, b) == kDiffTs);
  // Several changes accumulate.
  b = a; b.font_revision = 6; b.pixel_size = 16;
  EXPECT(Diff(a, b) == (kDiffFont | kDiffSize));
  EXPECT(!Equal(a, b));

  // Renderable: no focus, no images, reflow, no wide top, non-empty page.
  EXPECT(Renderable(-1, false, false, false, 10));
  EXPECT(!Renderable(0, false, false, false, 10));
  EXPECT(!Renderable(-1, true, false, false, 10));
  EXPECT(!Renderable(-1, false, true, false, 10));
  EXPECT(!Renderable(-1, false, false, true, 10));
  EXPECT(!Renderable(-1, false, false, false, 0));
  std::puts("page_prerender_policy: ok");
  return 0;
}
