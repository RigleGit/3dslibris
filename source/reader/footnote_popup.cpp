/*
    3dslibris - footnote_popup.cpp

    Footnote overlay state and drawing. See footnote_popup.h.
*/

#include "reader/footnote_popup.h"

#include <stdio.h>

#include "shared/orientation_utils.h"
#include "ui/text.h"

namespace footnote_popup {

namespace {

static const int kMargin = 4;
static const int kPad = 6;
// Keeps the status bar strip (clock/progress) of the screen that holds it free.
static const int kStatusReserve = 28;

struct Geometry {
  bool popup_left;
  int width, height;
  int x0, y0, x1, y1;       // panel rectangle
  int text_x, text_y;       // first text line top-left
  int line_height;
  int footer_y;             // top of the footer text line
  int visible_lines;
};

static bool PopupIsLeftBuffer(uint8_t link_screen_index,
                              unsigned char orientation) {
  const bool first_left = orientation_utils::FirstScreenIsLeft(orientation);
  return link_screen_index == 0 ? !first_left : first_left;
}

static Geometry ComputeGeometry(Text *ts, uint8_t link_screen_index,
                                unsigned char orientation) {
  Geometry g;
  g.popup_left = PopupIsLeftBuffer(link_screen_index, orientation);
  g.width = ts->LogicalWidthFor(g.popup_left);
  g.height = ts->LogicalHeightFor(g.popup_left);
  g.x0 = kMargin;
  g.y0 = kMargin;
  g.x1 = g.width - kMargin - 1;
  g.y1 = g.height - kStatusReserve - 1;
  g.line_height = (int)ts->GetHeight() + 1;
  g.text_x = g.x0 + kPad;
  g.text_y = g.y0 + kPad;
  g.footer_y = g.y1 - kPad - g.line_height;
  int avail = g.footer_y - 3 - g.text_y;
  g.visible_lines = avail / g.line_height;
  if (g.visible_lines < 1)
    g.visible_lines = 1;
  return g;
}

static int AdvanceThunk(void *context, uint32_t cp) {
  Text *ts = static_cast<Text *>(context);
  return (int)ts->GetAdvance(cp, TEXT_STYLE_BROWSER);
}

} // namespace

void Layout(State *s, Text *ts, unsigned char orientation) {
  if (!s || !ts)
    return;
  const int saved_style = ts->GetStyle();
  ts->SetStyle(TEXT_STYLE_BROWSER);
  const Geometry g = ComputeGeometry(ts, s->link_screen_index, orientation);
  footnote_utils::WrapNote(s->text, g.x1 - g.x0 - 2 * kPad, AdvanceThunk, ts,
                           &s->lines);
  s->visible_lines = g.visible_lines;
  s->scroll = 0;
  ts->SetStyle(saved_style);
}

void Scroll(State *s, int delta_lines) {
  if (!s)
    return;
  s->scroll = footnote_utils::ClampScroll(s->scroll + delta_lines,
                                          (int)s->lines.size(),
                                          s->visible_lines);
}

void Draw(Text *ts, const State &s, unsigned char orientation) {
  if (!ts)
    return;
  const int saved_style = ts->GetStyle();
  u16 *saved_screen = ts->GetScreen();
  ts->SetStyle(TEXT_STYLE_BROWSER);
  const Geometry g = ComputeGeometry(ts, s.link_screen_index, orientation);
  u16 *target = g.popup_left ? ts->screenleft : ts->screenright;
  ts->SetScreen(target);
  ts->ClearTextColorOverride();

  const u16 fg = ts->GetFgColor();
  const u16 bg = ts->GetBgColor();
  ts->FillRect((u16)g.x0, (u16)g.y0, (u16)g.x1, (u16)g.y1, bg);
  ts->DrawRect((u16)g.x0, (u16)g.y0, (u16)g.x1, (u16)g.y1, fg);

  const int ascent = (int)ts->GetAscent();
  const int total = (int)s.lines.size();
  for (int row = 0; row < g.visible_lines; ++row) {
    const int index = s.scroll + row;
    if (index >= total)
      break;
    const footnote_utils::LineSpan &span = s.lines[(size_t)index];
    ts->SetPen((u16)g.text_x,
               (u16)(g.text_y + row * g.line_height + ascent));
    for (size_t k = 0; k < span.length; ++k)
      ts->PrintChar(s.text[span.begin + k], TEXT_STYLE_BROWSER);
  }

  // Footer: separator, key hints, scroll position.
  ts->FillRect((u16)(g.x0 + kPad), (u16)(g.footer_y - 2),
               (u16)(g.x1 - kPad), (u16)(g.footer_y - 2), fg);
  ts->SetPen((u16)g.text_x, (u16)(g.footer_y + ascent));
  ts->PrintString("A:go to note  B:close", TEXT_STYLE_BROWSER);
  if (total > g.visible_lines) {
    char pos[16];
    snprintf(pos, sizeof(pos), "%d/%d", s.scroll + 1,
             total - g.visible_lines + 1);
    const int w = ts->GetStringWidth(pos, TEXT_STYLE_BROWSER);
    ts->SetPen((u16)(g.x1 - kPad - w), (u16)(g.footer_y + ascent));
    ts->PrintString(pos, TEXT_STYLE_BROWSER);
  }

  ts->MarkScreenDirty(target);
  ts->SetScreen(saved_screen);
  ts->SetStyle(saved_style);
}

} // namespace footnote_popup
