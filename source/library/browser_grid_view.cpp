#include "library/browser_grid_view.h"

#include <cstring>
#include <algorithm>
#include <vector>

#include "book/book.h"
#include "shared/debug_log.h"
#include "library/browser_grid_geometry_utils.h"
#include "library/browser_presentation_hit_utils.h"
#include "library/browser_presentation_utils.h"
#include "library/browser_view_utils.h"
#include "shared/text_wrap_adapter.h"
#include "stats/reading_stats.h"
#include "ui/button.h"
#include "ui/text.h"

BrowserGridMarqueeState::BrowserGridMarqueeState()
    : book(NULL), strip(NULL), bg_strip(NULL), strip_w(0), strip_h(0),
      strip_x(0), strip_y(0), blit_w(0), scroll_offset(0), painted_offset(-1),
      scroll_timer(0),
      end_timer(0), color_mode(-1), bg_color(0xFFFF), active(false) {}

void BrowserGridMarqueeState::Reset() {
  delete[] strip;
  delete[] bg_strip;
  strip = NULL;
  bg_strip = NULL;
  book = NULL;
  display_name.clear();
  strip_w = strip_h = strip_x = strip_y = blit_w = 0;
  scroll_offset = scroll_timer = end_timer = 0;
  painted_offset = -1;
  color_mode = -1;
  bg_color = 0xFFFF;
  active = false;
}

namespace browser_grid_view {

int HitTestBookIndex(int x, int y, int page_start, int book_count) {
  return browser_presentation_hit_utils::HitTestGridBookIndex(
      x, y, page_start, book_count, kGridX0, kGridY0, kCellW, kCellH, kGridCols,
      kGridRows, kPageCapacity);
}

void BuildMarquee(Text *ts, BrowserGridMarqueeState &marquee, Book *book,
                  const std::string &name, unsigned char style, int x,
                  int baseline_y, int vis_w) {
  // Each chunk is rendered on its own so that the strip can be wider than the
  // offscreen buffer: no part of a long title is left out of the scroll.
  const int kChunkW = 230;
  const int kMaxStripW = 4096;
  const int lh = ts->GetHeight();
  const int sh = lh + 2;
  int glyph_top = baseline_y - lh;
  if (glyph_top < 0)
    glyph_top = 0;
  const int stride = ts->BufferStride();

  marquee.Reset();
  marquee.book = book;
  marquee.display_name = name;
  marquee.strip_h = sh;
  marquee.strip_x = x;
  marquee.strip_y = glyph_top;
  marquee.blit_w = vis_w;
  marquee.bg_strip = new unsigned short[vis_w * sh];
  for (int r = 0; r < sh; r++) {
    memcpy(marquee.bg_strip + r * vis_w,
           ts->screenright + (glyph_top + r) * stride + x,
           vis_w * sizeof(unsigned short));
  }
  const int bg_pixels = vis_w * sh;
  u32 r_acc = 0, g_acc = 0, b_acc = 0;
  for (int i = 0; i < bg_pixels; i++) {
    u16 c = marquee.bg_strip[i];
    r_acc += ((c >> 11) & 0x1F) << 3 | ((c >> 11) & 0x1F) >> 2;
    g_acc += ((c >> 5) & 0x3F) << 2 | ((c >> 5) & 0x3F) >> 4;
    b_acc += (c & 0x1F) << 3 | (c & 0x1F) >> 2;
  }
  marquee.bg_color = (u16)(((r_acc / bg_pixels) >> 3 << 11) |
                           ((g_acc / bg_pixels) >> 2 << 5) |
                           ((b_acc / bg_pixels) >> 3));

  std::vector<text_wrap_utils::Line> chunks;
  text_wrap_adapter::Wrap(ts, style, kChunkW, name, &chunks);

  struct Piece {
    int w;
    std::vector<unsigned short> px;
  };
  std::vector<Piece> pieces;
  const int gap = ts->GetAdvance(' ', style);
  int total_w = 0;
  u16 *saved_screen = ts->GetScreen();
  const int saved_ml = ts->margin.left;
  const int saved_mr = ts->margin.right;
  ts->SetScreen(ts->offscreen);
  ts->margin.left = 0;
  ts->margin.right = 0;
  for (size_t i = 0; i < chunks.size() && total_w < kMaxStripW; i++) {
    const std::string chunk =
        name.substr(chunks[i].start, chunks[i].end - chunks[i].start);
    for (int r = 0; r < sh; r++)
      std::fill(ts->offscreen + (glyph_top + r) * stride,
                ts->offscreen + (glyph_top + r) * stride + kChunkW + 8,
                marquee.bg_color);
    ts->SetPen(0, baseline_y);
    ts->PrintString(chunk.c_str(), style);
    int w = ts->GetPenX();
    if (w < 1)
      w = 1;
    if (w > kChunkW + 8)
      w = kChunkW + 8;
    Piece piece;
    piece.w = w;
    piece.px.resize((size_t)w * sh);
    for (int r = 0; r < sh; r++)
      memcpy(&piece.px[(size_t)r * w],
             ts->offscreen + (glyph_top + r) * stride,
             w * sizeof(unsigned short));
    total_w += w + (i + 1 < chunks.size() ? gap : 0);
    pieces.push_back(piece);
  }
  ts->margin.left = saved_ml;
  ts->margin.right = saved_mr;
  ts->SetScreen(saved_screen);

  marquee.strip_w = total_w;
  marquee.strip = new unsigned short[(size_t)total_w * sh];
  std::fill(marquee.strip, marquee.strip + (size_t)total_w * sh,
            marquee.bg_color);
  int cursor = 0;
  for (size_t i = 0; i < pieces.size(); i++) {
    for (int r = 0; r < sh; r++)
      memcpy(marquee.strip + (size_t)r * total_w + cursor,
             &pieces[i].px[(size_t)r * pieces[i].w],
             pieces[i].w * sizeof(unsigned short));
    cursor += pieces[i].w + gap;
  }
  marquee.scroll_offset = 0;
  marquee.scroll_timer = 0;
  marquee.color_mode = ts->GetColorMode();
  marquee.active = true;
}

void DrawPage(const BrowserDrawContext &ctx, BrowserGridMarqueeState &marquee,
              int page_start) {
  const int book_count = (int)ctx.books->size();
  for (int i = page_start;
       i < book_count && i < page_start + kPageCapacity; i++) {
    int page_idx = i - page_start;
    int col = page_idx % kGridCols;
    int row = page_idx / kGridCols;
    int btnX = kGridX0 + col * kCellW;
    int btnY = kGridY0 + row * kCellH;

    (*ctx.buttons)[page_idx]->Draw(ctx.ts->screenright,
                            (*ctx.books)[i] == ctx.selected_book);

    const bool has_cover = (*ctx.books)[i]->coverPixels != NULL;

    if (has_cover) {
      const int inner_pad_x = 4;
      const int inner_pad_y = 4;
      const int inner_w = kCoverW - inner_pad_x * 2;
      const int inner_h = kCoverH - inner_pad_y * 2;
      int draw_w = 0;
      int draw_h = 0;
      browser_grid_geometry_utils::FitRectPreserveAspect(
          (*ctx.books)[i]->coverWidth, (*ctx.books)[i]->coverHeight, inner_w,
          inner_h, &draw_w, &draw_h);
      int cx = btnX + 2 + inner_pad_x + (inner_w - draw_w) / 2;
      int cy = btnY + 2 + inner_pad_y + (inner_h - draw_h) / 2;
      int w = ctx.ts->display.height;
      // Every row uses the same nearest-neighbor source columns.
      int source_x[kCoverW];
      for (int px = 0; px < draw_w; px++)
        source_x[px] =
            px * (*ctx.books)[i]->coverWidth / draw_w;
      ctx.ts->MarkScreenDirtyRect(ctx.ts->screenright, cx, cy,
                                  cx + draw_w, cy + draw_h);
      for (int py = 0; py < draw_h && (cy + py) < 320; py++) {
        const int src_y = py * (*ctx.books)[i]->coverHeight / draw_h;
        int left = 0;
        int right = draw_w;
        browser_grid_geometry_utils::RoundedRectRowSpan(
            py, draw_w, draw_h, 5, &left, &right);
        if (right > 240 - cx)
          right = 240 - cx;
        const u16 *src = (*ctx.books)[i]->coverPixels +
                         src_y * (*ctx.books)[i]->coverWidth;
        u16 *dst = ctx.ts->screenright + (cy + py) * w + cx;
        if (draw_w == (*ctx.books)[i]->coverWidth && right > left) {
          memcpy(dst + left, src + left, (right - left) * sizeof(u16));
        } else {
          for (int px = left; px < right; ++px)
            dst[px] = src[source_x[px]];
        }
      }
    }

    if ((*ctx.books)[i] == ctx.selected_book) {
      ctx.ts->DrawRect(btnX - 2, btnY - 2, btnX + kCellW + 2, btnY + kCellH + 2,
                       0xF800);
      ctx.ts->DrawRect(btnX - 3, btnY - 3, btnX + kCellW + 3, btnY + kCellH + 3,
                       0xF800);
      ctx.ts->SetStyle(TEXT_STYLE_BOLD);
    } else {
      ctx.ts->SetStyle(TEXT_STYLE_REGULAR);
    }

    ctx.ts->SetPixelSize(10);
    std::string display_name =
        browser_presentation_utils::BuildBrowserDisplayName((*ctx.books)[i]);
    if (has_cover) {
      if (!display_name.empty()) {
        const char *dname = display_name.c_str();
        unsigned char cur_style = (unsigned char)ctx.ts->GetStyle();
        // GetStringWidth() returns a byte and wraps for names wider than 255px.
        int full_w = ctx.ts->GetStringAdvance(dname);
        Book *book_i = (*ctx.books)[i];
        Book *sel = ctx.selected_book;
        bool overflows = full_w > kCellW;
        bool is_selected = book_i == sel;

        int saved_margin_right = ctx.ts->margin.right;
        bool saved_clip = ctx.ts->IsClipToContentEnabled();
        bool saved_wrap = ctx.ts->IsAutoWrapEnabled();

        ctx.ts->margin.right = ctx.ts->display.width - (btnX + kCellW);
        ctx.ts->SetClipToContentEnabled(true);
        ctx.ts->SetAutoWrapEnabled(false);

        if (is_selected && overflows) {
          marquee.painted_offset = -1;
          int current_color_mode = ctx.ts->GetColorMode();
          if (marquee.book != book_i || marquee.display_name != display_name ||
              marquee.color_mode != current_color_mode) {
            const int vis_w = (btnX + kCellW <= ctx.ts->display.width)
                                  ? kCellW
                                  : ctx.ts->display.width - btnX;
            BuildMarquee(ctx.ts, marquee, book_i, display_name, cur_style,
                         btnX, btnY + kTitleOffsetY, vis_w);
          }
        } else if (is_selected && !overflows) {
          marquee.Reset();
        }

        if (!(is_selected && overflows)) {
          ctx.ts->SetPen(btnX, btnY + kTitleOffsetY);
          ctx.ts->PrintString(dname, cur_style);
        }

        ctx.ts->margin.right = saved_margin_right;
        ctx.ts->SetClipToContentEnabled(saved_clip);
        ctx.ts->SetAutoWrapEnabled(saved_wrap);
      }
    } else {
      const int inner_pad_x = 4;
      const int inner_pad_y = 4;
      const int cover_x = btnX + 2;
      const int cover_y = btnY + 2;
      const int fill_x = cover_x + inner_pad_x;
      const int fill_y = cover_y + inner_pad_y;
      const int fill_w = kCoverW - inner_pad_x * 2;
      const int fill_h = kCoverH - inner_pad_y * 2;
      const browser_view_utils::ListRowPalette palette =
          browser_view_utils::PaletteForListRow(
              false, ctx.ts->GetColorMode());
      const unsigned short fill = palette.fill;
      const int stride = ctx.ts->display.height;
      ctx.ts->MarkScreenDirtyRect(ctx.ts->screenright, fill_x, fill_y,
                                  fill_x + fill_w, fill_y + fill_h);
      for (int py = 0; py < fill_h && (fill_y + py) < 320; py++) {
        int left = 0, right = 0;
        browser_grid_geometry_utils::RoundedRectRowSpan(
            py, fill_w, fill_h, 5, &left, &right);
        right = std::min(right, 240 - fill_x);
        if (left < right) {
          u16 *row = ctx.ts->screenright + (fill_y + py) * stride + fill_x;
          std::fill(row + left, row + right, fill);
        }
      }
      browser_presentation_utils::DrawWrappedTitleInsideCover(
          ctx.ts, display_name, cover_x, cover_y, kCoverW, kCoverH,
          TEXT_STYLE_BROWSER);
    }

    if (!(*ctx.books)[i]->IsBrowserFolder()) {
      Book *entry = (*ctx.books)[i];
      int pos = entry->GetPosition();
      char msg[16];
      const reading_stats::ProgressKind kind = reading_stats::ProgressLabel(
          ctx.stats, entry->GetFolderName(), entry->GetFileName(), msg,
          sizeof(msg));
      if (kind == reading_stats::kProgressUnknown) {
        if (pos > 0)
          snprintf(msg, sizeof(msg), "Pg %d", pos + 1);
        else
          snprintf(msg, sizeof(msg), "NEW");
      }
      ctx.ts->SetPen(btnX, btnY + kProgressOffsetY);
      ctx.ts->PrintString(msg);
      if (kind == reading_stats::kProgressDone)
        browser_presentation_utils::DrawFinishedCheck(
            ctx.ts, btnX + ctx.ts->GetStringAdvance(msg) + 3,
            btnY + kProgressOffsetY - 8, ctx.ts->GetFgColor());
    }
  }
}

void TickMarquee(Text *ts, BrowserGridMarqueeState &marquee) {
  if (!marquee.active || !marquee.strip || !marquee.bg_strip)
    return;

  const int kPauseFrames = 60;
  const int scroll_max = marquee.strip_w - marquee.blit_w;

  if (marquee.scroll_timer < kPauseFrames) {
    marquee.scroll_timer++;
  } else if (marquee.scroll_offset >= scroll_max) {
    if (marquee.end_timer < kPauseFrames) {
      marquee.end_timer++;
    } else {
      marquee.scroll_offset = 0;
      marquee.scroll_timer = 0;
      marquee.end_timer = 0;
    }
  } else {
    marquee.scroll_offset++;
  }

  if (marquee.painted_offset == marquee.scroll_offset)
    return;

  const int fb_stride = ts->display.height;
  const int tx = marquee.strip_x;
  const int ty = marquee.strip_y;
  const int sh = marquee.strip_h;
  const int sw = marquee.strip_w;
  const int off = marquee.scroll_offset;
  const int bw = marquee.blit_w;

  int blit_w = bw;
  if (blit_w + off > sw)
    blit_w = sw - off;
  if (blit_w <= 0)
    return;

  for (int row = 0; row < sh; row++) {
    if (ty + row >= ts->display.height)
      break;
    unsigned short *dst = ts->screenright + (ty + row) * fb_stride + tx;
    memcpy(dst, marquee.bg_strip + row * bw, bw * sizeof(unsigned short));
    const unsigned short *src = marquee.strip + row * sw + off;
    for (int col = 0; col < blit_w; col++) {
      if (src[col] != marquee.bg_color)
        dst[col] = src[col];
    }
  }

  marquee.painted_offset = off;
  ts->MarkScreenDirtyRect(ts->screenright, tx, ty, tx + bw, ty + sh);
}

} // namespace browser_grid_view
