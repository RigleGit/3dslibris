/*
    3dslibris - page_prerender_policy.h
    New 3DS reader module by Rigle.

    Summary:
    - Pure key and decisions for the idle page pre-render (host-testable).
    - A pre-rendered page may be copied in place of a normal draw only when
      every input the draw reads is identical (Equal), the buffers were not
      stale-aged out, and the page itself is still the same resident object.
*/

#pragma once

#include <stdint.h>

namespace page_prerender {

// Free RAM (osGetMemRegionFree) required to allocate or keep the two spare
// 400x400 RGB565 surfaces (640 KiB). Anything lower releases them.
static const uint32_t kMinFreeBytes = 16u * 1024u * 1024u;

// New 3DS only: the Old 3DS has no headroom to spare for two extra surfaces
// (reflow page budget there is 512 KiB), and the emulator cannot model it.
inline bool Enabled(bool is_new_3ds, uint32_t free_bytes) {
  return is_new_3ds && free_bytes >= kMinFreeBytes;
}

struct Key {
  const void *book;
  const void *page;     // Page object
  const void *buf;      // its token buffer (changes if evicted and reloaded)
  int length;
  int page_index;
  int page_count;
  unsigned layout_revision;
  unsigned font_revision;
  unsigned pixel_size;
  int color_mode;
  int orientation;
  int bookmarked;       // page number string differs ("n*")
  int focused_link;     // must be -1: SetPage clears it
  unsigned selectables; // rendered_selectables_.size() produced by the draw
  int margin_left, margin_right, margin_top, margin_bottom;
  int linespacing;
  int fg_override, bg_override; // usefgcolor / usebgcolor
  unsigned fg_color, bg_rgb;
};

enum DiffBit {
  kDiffBook = 1u << 0,
  kDiffPage = 1u << 1,
  kDiffBuf = 1u << 2,
  kDiffIndex = 1u << 3,
  kDiffLayout = 1u << 4,
  kDiffFont = 1u << 5,
  kDiffSize = 1u << 6,
  kDiffColor = 1u << 7,
  kDiffOrient = 1u << 8,
  kDiffBookmark = 1u << 9,
  kDiffFocus = 1u << 10,
  kDiffSelectables = 1u << 11,
  kDiffMargins = 1u << 12,
  kDiffTs = 1u << 13,
  kDiffCount = 1u << 14,
};

inline unsigned Diff(const Key &a, const Key &b) {
  unsigned d = 0;
  if (a.book != b.book) d |= kDiffBook;
  if (a.page != b.page) d |= kDiffPage;
  if (a.buf != b.buf || a.length != b.length) d |= kDiffBuf;
  if (a.page_index != b.page_index) d |= kDiffIndex;
  if (a.page_count != b.page_count) d |= kDiffCount;
  if (a.layout_revision != b.layout_revision) d |= kDiffLayout;
  if (a.font_revision != b.font_revision) d |= kDiffFont;
  if (a.pixel_size != b.pixel_size) d |= kDiffSize;
  if (a.color_mode != b.color_mode) d |= kDiffColor;
  if (a.orientation != b.orientation) d |= kDiffOrient;
  if (a.bookmarked != b.bookmarked) d |= kDiffBookmark;
  if (a.focused_link != b.focused_link) d |= kDiffFocus;
  if (a.selectables != b.selectables) d |= kDiffSelectables;
  if (a.margin_left != b.margin_left || a.margin_right != b.margin_right ||
      a.margin_top != b.margin_top || a.margin_bottom != b.margin_bottom)
    d |= kDiffMargins;
  if (a.linespacing != b.linespacing || a.fg_override != b.fg_override ||
      a.bg_override != b.bg_override || a.fg_color != b.fg_color ||
      a.bg_rgb != b.bg_rgb)
    d |= kDiffTs;
  return d;
}

inline bool Equal(const Key &a, const Key &b) { return Diff(a, b) == 0; }

// A pre-render is only valid for a draw that has no link focus and is not
// showing the focus box of another page.
inline bool Renderable(int focused_link, bool has_images, bool fixed_layout,
                       bool wide_top_active, int length) {
  return focused_link < 0 && !has_images && !fixed_layout &&
         !wide_top_active && length > 0;
}

} // namespace page_prerender
