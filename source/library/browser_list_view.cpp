#include "library/browser_list_view.h"

#include "library/browser_grid_view.h"

#include "book/book.h"
#include "library/browser_presentation_hit_utils.h"
#include "library/browser_presentation_utils.h"
#include "library/browser_view_utils.h"
#include "stats/reading_stats.h"
#include "ui/text.h"

namespace browser_list_view {

int HitTestBookIndex(int x, int y, int page_start, int book_count,
                     int page_size) {
  return browser_presentation_hit_utils::HitTestListBookIndex(
      x, y, page_start, book_count, page_size, kRowX, kRowY0, kRowW, kRowH,
      kRowPitch);
}

void DrawPage(const BrowserDrawContext &ctx, BrowserGridMarqueeState &marquee,
              int page_start, int page_size) {
  const int book_count = (int)ctx.books->size();
  for (int i = page_start; i < book_count && i < page_start + page_size; i++) {
    const int row = i - page_start;
    const int row_x = kRowX;
    const int row_y = kRowY0 + row * kRowPitch;
    const bool selected = (*ctx.books)[i] == ctx.selected_book;
    const browser_view_utils::ListRowPalette palette =
        browser_view_utils::PaletteForListRow(selected, ctx.ts->GetColorMode());
    ctx.ts->FillRect((u16)row_x, (u16)row_y, (u16)(row_x + kRowW),
                     (u16)(row_y + kRowH), palette.fill);
    ctx.ts->DrawRect((u16)row_x, (u16)row_y, (u16)(row_x + kRowW),
                     (u16)(row_y + kRowH), palette.border);

    ctx.ts->SetPixelSize(10);
    ctx.ts->SetStyle(selected ? TEXT_STYLE_BOLD : TEXT_STYLE_REGULAR);
    ctx.ts->SetTextColorOverride(palette.text);
    std::string display_name =
        browser_presentation_utils::BuildBrowserDisplayName((*ctx.books)[i]);
    const int progress_x = row_x + kRowW - 44;
    const int title_width = progress_x - row_x - 6;
    // The wrapped title fills the row; lines beyond what fits are read by
    // selecting the row (it then scrolls).
    const int title_height = kRowH;
    int title_lines = (title_height - 2 * kTitlePadY) /
                      (ctx.ts->GetHeight() > 1 ? ctx.ts->GetHeight() : 1);
    if (title_lines > browser_view_utils::ListTitleMaxLines())
      title_lines = browser_view_utils::ListTitleMaxLines();
    const unsigned char title_style = (unsigned char)ctx.ts->GetStyle();
    // Only the selected row scrolls, and only when the wrapped name needs more
    // lines than the row has. Other rows wrap inside their box as before.
    const bool scrolls =
        selected &&
        browser_presentation_utils::CountWrappedTitleLines(
            ctx.ts, display_name, title_width, title_style) > title_lines;
    if (scrolls) {
      marquee.painted_offset = -1;
      const int color_mode = ctx.ts->GetColorMode();
      if (marquee.book != (*ctx.books)[i] ||
          marquee.display_name != display_name ||
          marquee.color_mode != color_mode) {
        const int line_h = ctx.ts->GetHeight();
        const int baseline = row_y + (kRowH - (line_h + 2)) / 2 + line_h;
        browser_grid_view::BuildMarquee(ctx.ts, marquee, (*ctx.books)[i],
                                        display_name, title_style,
                                        row_x + kTitlePadX, baseline,
                                        title_width - kTitlePadX * 2);
      }
    } else {
      if (selected)
        marquee.Reset();
      browser_presentation_utils::DrawWrappedTitleInsideCover(
          ctx.ts, display_name, row_x, row_y, title_width, title_height,
          title_style, kTitlePadY);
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
      ctx.ts->SetPen(progress_x, row_y + 14);
      ctx.ts->PrintString(msg);
      if (kind == reading_stats::kProgressDone)
        browser_presentation_utils::DrawFinishedCheck(
            ctx.ts, progress_x + ctx.ts->GetStringAdvance(msg) + 3, row_y + 6,
            palette.text);
    }
    ctx.ts->ClearTextColorOverride();
  }
}

} // namespace browser_list_view
