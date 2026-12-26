/*
 Copyright (C) 2007-2009 Ray Haleblian

 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation; either version 2 of the License, or
 (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with this program; if not, write to the Free Software
 Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA

 To contact the copyright holder: rayh23@sourceforge.net
*/

/*
  3DS port modifications by Rigle (summary):
  - Updated page draw flow for 3DS text buffers and status overlays.
  - Integrated inline-image draw tokens and page number placement.
  - Added safer clipping/margin behavior for rotated layouts.
*/

#include "book/page.h"

#include "book/book.h"
#include "shared/perf_turn.h"
#include "shared/screen_dimensions.h"
#include "book/inline_image_layout.h"
#include "book/page_alignment_utils.h"
#include "book/book_xml_css_style_utils.h"
#include "book/page_buffer_utils.h"
#include "shared/debug_log.h"
#include "shared/app_flow_utils.h"
#include "shared/orientation_utils.h"
#include "shared/publisher_color_utils.h"
#include "shared/text_render_layout_utils.h"
#include <algorithm>
#include <list>
#include <string>
#include <string.h>
#include <time.h>

#ifndef PAGE_RENDER_TRACE
#define PAGE_RENDER_TRACE 0
#endif

namespace {

// Only the most recently drawn page retains measurements. Keeping widths,
// rather than positions, leaves screen geometry and margins to the draw path.
struct AlignedLineWidthCache {
  struct Entry {
    size_t offset;
    int width;
    u8 pixel_size;
    u8 style;
  };
  const Page *owner = NULL;
  const Text *text = NULL;
  u32 font_revision = 0;
  unsigned int layout_revision = 0;
  size_t count = 0;
  static const size_t kMaxEntries = 128;
  Entry entries[kMaxEntries];

  void Forget(const Page *page) {
    if (owner == page) {
      owner = NULL;
      count = 0;
    }
  }

  void Prepare(const Page *page, const Text *ts, unsigned int revision) {
    const u32 fonts = ts->GetFontRevision();
    if (owner != page || text != ts || font_revision != fonts ||
        layout_revision != revision) {
      owner = page;
      text = ts;
      font_revision = fonts;
      layout_revision = revision;
      count = 0;
    }
  }
};

// Page drawing is confined to the main thread, like Text and its font caches.
AlignedLineWidthCache aligned_line_width_cache;

void DrawSolidDecoration(Text *ts, int x0, int x1, int y, u16 color) {
  if (!ts || x1 <= x0 || y < 0)
    return;
  ts->FillRect((u16)x0, (u16)y, (u16)x1, (u16)(y + 1), color);
}

void DrawPatternedUnderline(Text *ts, int x0, int x1, int y, u16 color,
                            u8 underline_style) {
  if (!ts || x1 <= x0 || y < 0)
    return;
  switch (underline_style) {
  case UNDERLINE_STYLE_DOTTED:
    for (int x = x0; x < x1; x += 2)
      ts->FillRect((u16)x, (u16)y, (u16)std::min(x + 1, x1), (u16)(y + 1),
                   color);
    break;
  case UNDERLINE_STYLE_DASHED:
    for (int x = x0; x < x1; x += 5)
      ts->FillRect((u16)x, (u16)y, (u16)std::min(x + 3, x1), (u16)(y + 1),
                   color);
    break;
  case UNDERLINE_STYLE_WAVY:
    for (int x = x0; x < x1; x++) {
      const int y_offset = ((x - x0) % 4 < 2) ? 0 : 1;
      ts->FillRect((u16)x, (u16)(y + y_offset), (u16)(x + 1),
                   (u16)(y + y_offset + 1), color);
    }
    break;
  case UNDERLINE_STYLE_DOUBLE:
    DrawSolidDecoration(ts, x0, x1, y, color);
    DrawSolidDecoration(ts, x0, x1, y + 2, color);
    break;
  case UNDERLINE_STYLE_SOLID:
  default:
    DrawSolidDecoration(ts, x0, x1, y, color);
    break;
  }
}

void ExpandLinkBounds(inline_link_utils::LinkRect *rect, int x0, int y0, int x1,
                      int y1) {
  if (!rect || x1 <= x0 || y1 <= y0)
    return;
  if (!inline_link_utils::IsValidRect(*rect)) {
    rect->x0 = x0;
    rect->y0 = y0;
    rect->x1 = x1;
    rect->y1 = y1;
    return;
  }
  rect->x0 = std::min(rect->x0, x0);
  rect->y0 = std::min(rect->y0, y0);
  rect->x1 = std::max(rect->x1, x1);
  rect->y1 = std::max(rect->y1, y1);
}

u16 LinkTextColor(Text *ts) {
  if (!ts)
    return 0x001F;
  switch (ts->GetColorMode()) {
  case 1:
  case 4:
  case 5:
    return 0x7DFF;
  default:
    return 0x0013;
  }
}

// True when the row starting at buf[i] ends at a TEXT_SCREEN_BREAK rather than
// a '\n': the paginator placed it as the last row of the screen. Argument
// words are skipped with the same lengths DrawTokens consumes, so an argument
// that happens to equal '\n' (a font size of 10, say) is never read as a break.
bool RowEndsAtScreenBreak(const u32 *buf, u32 length, u32 i) {
  bool has_text = false;
  while (i < length) {
    const u32 c = buf[i];
    if (c == '\n')
      return false;
    if (c == TEXT_SCREEN_BREAK)
      return has_text;
    if (c == TEXT_HR_BOUNDS) {
      i += 3;
    } else if (c == TEXT_LINK_START || c == TEXT_RTL_LINE_PX ||
               c == TEXT_COLOR || c == TEXT_BG_COLOR ||
               c == TEXT_IMAGE_ALIGN || c == TEXT_IMAGE_AUTHOR_WIDTH ||
               c == TEXT_LINE_START_X || c == TEXT_FONT_SIZE ||
               c == TEXT_UNDERLINE_STYLE) {
      i += 2;
    } else if (c == TEXT_IMAGE) {
      return false;  // image rows size themselves; keep the regular path
    } else {
      if (c >= 32 && c < 0x110000)
        has_text = true;
      i++;
    }
  }
  return false;
}

// Consume only font-face transitions; decorations and layout remain separate.
bool ApplyFontFaceToken(Text *ts, u32 token, bool *mono) {
  if (token == TEXT_BOLD_ON)
    ts->bold = true;
  else if (token == TEXT_BOLD_OFF)
    ts->bold = false;
  else if (token == TEXT_ITALIC_ON)
    ts->italic = true;
  else if (token == TEXT_ITALIC_OFF)
    ts->italic = false;
  else if (token == TEXT_MONO_ON)
    *mono = true;
  else if (token == TEXT_MONO_OFF)
    *mono = false;
  else
    return false;
  return true;
}

// Pixel size used for superscript/subscript text drawn over a base size.
u8 ScriptPixelSize(u8 base) {
  return (u8)std::max(6, (int)(base * 0.70f));
}

u8 ResolveGlyphStyle(const Text *ts, bool mono) {
  // Index by mono/bold/italic without relying on numeric spacing of style IDs.
  static const u8 styles[2][2][2] = {
      {{TEXT_STYLE_REGULAR, TEXT_STYLE_ITALIC},
       {TEXT_STYLE_BOLD, TEXT_STYLE_BOLDITALIC}},
      {{TEXT_STYLE_MONO, TEXT_STYLE_MONO_ITALIC},
       {TEXT_STYLE_MONO_BOLD, TEXT_STYLE_MONO_BOLDITALIC}}};
  return styles[mono][ts->bold][ts->italic];
}

void PrintStyledGlyph(Text *ts, u32 c, bool mono) {
  ts->PrintChar(c, ResolveGlyphStyle(ts, mono));
}

} // namespace

Page::Page(Book *b) {
  book = b;
  buf = NULL;
  length = 0;
  capacity = 0;
  start = 0;
  end = 0;
  cached_inline_link_count_ = -1;
}

Page::~Page() {
  aligned_line_width_cache.Forget(this);
  buf = NULL;
}

void Page::InvalidateLinkCountCache() {
  cached_inline_link_count_ = -1;
}

void Page::SyncBufferAlias() {
  aligned_line_width_cache.Forget(this);
  rendered_selectables_.clear();
  buf = storage.empty() ? NULL : storage.data();
  length = (int)storage.size();
  capacity = (int)storage.capacity();
  cached_inline_link_count_ = -1;
}

void Page::SetBuffer(const u32 *src, int len) {
  search_events_.clear();
  if (len <= 0) {
    std::vector<u32>().swap(storage);
    SyncBufferAlias();
    return;
  }

  const size_t required_capacity =
      page_buffer_utils::RequiredPageBufferCodepoints((size_t)capacity,
                                                      (size_t)len);
  if ((size_t)capacity < required_capacity)
    storage.reserve(required_capacity);

  storage.resize(len);
  if (src)
    memcpy(storage.data(), src, len * sizeof(u32));
  SyncBufferAlias();
}

void Page::AdoptBuffer(page_buffer_utils::OwnedPageBuffer *owned) {
  search_events_.clear();
  if (!owned) {
    SetBuffer(NULL, 0);
    return;
  }

  const size_t len = owned->codepoints.size();
  if (len == 0) {
    SetBuffer(NULL, 0);
    owned->codepoints.clear();
    return;
  }

  storage.swap(owned->codepoints);
  SyncBufferAlias();
}

void Page::FreeBuffer() {
  std::vector<SelectableRenderEntry>().swap(rendered_selectables_);
  page_search::Events().swap(search_events_);
  std::vector<u32>().swap(storage);
  SyncBufferAlias();
}

size_t Page::GetSelectableCount() const {
  if (cached_inline_link_count_ < 0)
    cached_inline_link_count_ =
        (int)inline_link_utils::CountSelectableItemsInBuffer(buf, length);
  return (size_t)cached_inline_link_count_;
}

// One draw owns its traversal state; helpers share it without copying tokens or
// adding another page-sized buffer. Selection and search bounds retain draw order.
struct Page::DrawState {
  struct SearchRect {
    inline_link_utils::LinkRect bounds;
    u16 *screen;
    int baseline;
  };

  Text *ts;
  const Page *page_owner;
  Book *book;
  const u32 *buf;
  const int length;
  const Highlight *highlight;
  std::vector<SelectableRenderEntry> &rendered_selectables_;
  std::vector<SearchRect> search_rects;
  const bool saved_auto_wrap;
  const bool saved_clip_to_content;
  const u8 saved_pixel_size;
  const int savedBottomMargin;
  const int leftBottomMargin;
  const int rightBottomMargin;
  const unsigned char orientation;
  u16 *first_screen;
  u16 *second_screen;
  const int first_render_bottom_margin;
  const int second_render_bottom_margin;
#ifdef OFFSCREEN
  u16 *pushscreen;
#endif

  bool on_first_screen = true;
  bool underline = false;
  u8 underline_style = UNDERLINE_STYLE_SOLID;
  bool overline = false;
  bool strikethrough = false;
  bool superscript = false;
  bool subscript = false;
  int script_normal_height = 0;
  u8 script_saved_pixelsize = 0;
  bool mono = false;
  // Publisher colour (TEXT_COLOR / TEXT_BG_COLOR) and its resolved form.
  u32 pub_color_arg = 0;
  u32 pub_bg_arg = 0;
  publisher_color_utils::GlyphColors pub_colors = {false, 0, false, 0};
  bool link_active = false;
  u16 active_link_href_id = 0;
  int active_link_render_index = -1;
  u16 i = 0;
  InlineImageContext next_image_context = INLINE_IMAGE_CONTEXT_DEFAULT;
  u8 next_image_align = 0; // 0=center/default, 1=left, 2=right
  int next_image_author_width = 0; // per-instance; 0=intrinsic dimensions
  bool rtl_paragraph = false;
  u32 rtl_line_px = 0;
  bool in_preformatted_block = false;
  book_xml_css_style_utils::TextAlign paragraph_align =
      book_xml_css_style_utils::TextAlign::Left;
  // Alignment resets on newlines without suppressing consecutive blank lines.
  bool line_alignment_pending = true;
  // Justification of the line being drawn: extra pixels added to each of its
  // inter-word spaces (first `justify_remainder` spaces get one more).
  bool justify_line_active = false;
  int justify_gaps = 0;
  int justify_base = 0;
  int justify_remainder = 0;
  int justify_gap_index = 0;

#if defined(DSLIBRIS_DEBUG) && PAGE_RENDER_TRACE
  std::string render_line_text;
  bool render_line_started = false;
  int render_line_y = 0;
  int render_line_screen = 0;
#endif

  DrawState(Page &page, Text *text, const Highlight *match)
      : ts(text), page_owner(&page), book(page.book), buf(page.buf), length(page.length),
        highlight(match), rendered_selectables_(page.rendered_selectables_),
        saved_auto_wrap(ts->IsAutoWrapEnabled()),
        saved_clip_to_content(ts->IsClipToContentEnabled()),
        saved_pixel_size(ts->GetPixelSize()),
        savedBottomMargin(ts->margin.bottom),
        leftBottomMargin(savedBottomMargin),
        rightBottomMargin(text_render_layout_utils::
            ResolveCompactReadingBottomMargin(ts->margin.bottom)),
        orientation(book ? (unsigned char)book->GetOrientation()
                         : orientation_utils::ORIENT_TURNED_LEFT),
        first_screen(orientation_utils::FirstScreenIsLeft(orientation)
                         ? ts->screenleft : ts->screenright),
        second_screen(orientation_utils::FirstScreenIsLeft(orientation)
                          ? ts->screenright : ts->screenleft),
        first_render_bottom_margin(text_render_layout_utils::
            ResolveReadingScreenRenderBottomMarginForOrientation(
                orientation, 0, leftBottomMargin, rightBottomMargin)),
        second_render_bottom_margin(text_render_layout_utils::
            ResolveReadingScreenRenderBottomMarginForOrientation(
                orientation, 1, leftBottomMargin, rightBottomMargin)) {}

  void BeginDrawing();
  void DrawTokens();
  bool DrawNewLine();
  void DrawScreenBreak();
  bool DrawInlineImage();
  void AlignGlyph();
  void PrepareJustifiedLine();
  int MeasureAlignedWidth();
  void DrawGlyph(u32 c);
  void ResolvePublisherColors();
  void DrawHighlights();
  void DrawDecorations(int glyph_x0, int glyph_x1);
  bool AdvanceToNextScreen();
  text_render_layout_utils::ReadingScreenMetrics CurrentReadingMetrics() const;
  void AppendRenderChar(u32 cp);
  void FlushRenderLine(const char *event);
  void TraceFooter();
};

void Page::DrawState::BeginDrawing() {
  aligned_line_width_cache.Prepare(
      page_owner, ts, book ? book->GetLayoutRevision() : 0);
  // Reflowed buffers already carry line breaks; per-glyph wrapping breaks RTL.
  ts->SetAutoWrapEnabled(false);
  ts->SetClipToContentEnabled(true);
  ts->InitPen();
  ts->linebegan = false;
  ts->italic = false;
  ts->bold = false;
  rendered_selectables_.clear();
#ifdef OFFSCREEN
  pushscreen = ts->screen;
  ts->SetScreen(ts->offscreen);
#else
  ts->SetScreen(first_screen);
#endif
  TraceFooter();
  // Keep ts->margin.bottom at the orientation-aware unguarded render margin.
  // The footer guard from ResolveReadingScreenMetrics is only the pagination
  // threshold, not the pixel clip boundary. Using the physical left-screen
  // margin here in landscape makes TextRenderer advance before Page does and
  // desynchronizes their active-screen state.
  ts->margin.bottom = first_render_bottom_margin;
  // Clear both page buffers through Text API so dirty flags stay coherent.
  ts->SetScreen(ts->screenleft);
  if (book) {
    book->DrawTopGradientBackground();
    ts->MarkScreenDirty(ts->screenleft);
  } else {
    ts->ClearScreen();
  }
  ts->SetScreen(ts->screenright);
  if (book) {
    book->DrawBottomGradientBackground();
    ts->MarkScreenDirty(ts->screenright);
  } else {
    ts->ClearScreen();
  }
  ts->SetScreen(first_screen);
}

text_render_layout_utils::ReadingScreenMetrics
Page::DrawState::CurrentReadingMetrics() const {
  return text_render_layout_utils::ResolveReadingScreenMetricsForOrientation(
      orientation, on_first_screen ? 0 : 1, leftBottomMargin,
      rightBottomMargin);
}

void Page::DrawState::AppendRenderChar(u32 cp) {
#if defined(DSLIBRIS_DEBUG) && PAGE_RENDER_TRACE
  if (!render_line_started) {
    render_line_started = true;
    render_line_y = (int)ts->GetPenY();
    render_line_screen = on_first_screen ? 0 : 1;
    render_line_text.clear();
  }
  if (render_line_text.size() >= 96)
    return;
  if (cp >= 32 && cp < 127)
    render_line_text.push_back((char)cp);
  else if (cp >= 128)
    render_line_text.push_back('?');
#else
  (void)cp;
#endif
}

void Page::DrawState::FlushRenderLine(const char *event) {
#if defined(DSLIBRIS_DEBUG) && PAGE_RENDER_TRACE
  if (!render_line_started)
    return;
  const text_render_layout_utils::ReadingScreenMetrics metrics =
      text_render_layout_utils::ResolveReadingScreenMetricsForOrientation(
          orientation, render_line_screen, leftBottomMargin,
          rightBottomMargin);
  DBG_LOGF_CAT(
      ts->GetReporter(), DBG_LEVEL_DEBUG, DBG_CAT_EPUB,
      "LINETRACE render %s scr=%d y=%d current_pen=(%d,%d) h=%d ls=%d maxH=%d botM_guard=%d render_bottom=%d fits=%d text=\"%s\"",
      event ? event : "line", render_line_screen, render_line_y,
      (int)ts->GetPenX(), (int)ts->GetPenY(), ts->GetHeight(),
      ts->linespacing, metrics.max_height, metrics.bottom_margin,
      text_render_layout_utils::
          ResolveReadingScreenRenderBottomMarginForOrientation(
              orientation, render_line_screen, leftBottomMargin,
              rightBottomMargin),
      text_render_layout_utils::CurrentLineFitsScreen(
          render_line_y, ts->GetHeight(), ts->linespacing,
          metrics.max_height, metrics.bottom_margin)
          ? 1
          : 0,
      render_line_text.c_str());
  render_line_started = false;
  render_line_text.clear();
#else
  (void)event;
#endif
}

void Page::DrawState::TraceFooter() {
#if defined(DSLIBRIS_DEBUG) && PAGE_RENDER_TRACE
  DBG_LOGF_CAT(
      ts->GetReporter(), DBG_LEVEL_DEBUG, DBG_CAT_EPUB,
      "LINETRACE render footer first_left=%d leftBottom=%d rightBottom=%d guard_left=%d guard_right=%d first_screen=%s px=%d h=%d",
      first_screen == ts->screenleft ? 1 : 0, leftBottomMargin,
      rightBottomMargin,
      text_render_layout_utils::ResolveReadingScreenMetricsForOrientation(
          orientation, 0, leftBottomMargin, rightBottomMargin)
          .bottom_margin,
      text_render_layout_utils::ResolveReadingScreenMetricsForOrientation(
          orientation, 1, leftBottomMargin, rightBottomMargin)
          .bottom_margin,
      first_screen == ts->screenleft ? "left" : "right", (int)ts->GetPixelSize(),
      ts->GetHeight());
#endif
}

bool Page::DrawState::AdvanceToNextScreen() {
  FlushRenderLine("advance-screen-before");
  if (ts->GetScreen() == first_screen) {
#ifdef OFFSCREEN
    ts->SetScreen(second_screen);
    ts->CopyScreen(ts->offscreen, ts->screen);
    ts->SetScreen(ts->offscreen);
#else
    ts->SetScreen(second_screen);
#endif
    on_first_screen = false;
    ts->margin.bottom = second_render_bottom_margin;
#ifdef OFFSCREEN
    if (book) {
      if (ts->GetScreen() == ts->screenright)
        book->DrawBottomGradientBackground();
      else
        book->DrawTopGradientBackground();
      ts->MarkScreenDirty(ts->GetScreen());
    } else {
      ts->ClearScreen();
    }
#endif
    // BeginDrawing already cleared both physical page buffers.
    ts->InitPen();
    ts->linebegan = false;
#if defined(DSLIBRIS_DEBUG) && PAGE_RENDER_TRACE
    DBG_LOGF_CAT(
        ts->GetReporter(), DBG_LEVEL_DEBUG, DBG_CAT_EPUB,
        "LINETRACE render advance-screen-after scr=%d pen=(%d,%d) bottom=%d",
        on_first_screen ? 0 : 1, (int)ts->GetPenX(), (int)ts->GetPenY(),
        ts->margin.bottom);
#endif
    return true;
  }
  return false;
}

void Page::DrawState::DrawTokens() {
  while (i < length) {
    u32 c = buf[i];
    if (c == TEXT_PARAGRAPH_RTL) {
      rtl_paragraph = true;
      i++;
      continue;
    } else if (c == TEXT_PARAGRAPH_LTR) {
      rtl_paragraph = false;
      rtl_line_px = 0;
      i++;
      continue;
    } else if (c == TEXT_PARAGRAPH_LEFT) {
      paragraph_align = book_xml_css_style_utils::TextAlign::Left;
      i++;
      continue;
    } else if (c == TEXT_PARAGRAPH_CENTER) {
      paragraph_align = book_xml_css_style_utils::TextAlign::Center;
      i++;
      continue;
    } else if (c == TEXT_PARAGRAPH_RIGHT) {
      paragraph_align = book_xml_css_style_utils::TextAlign::Right;
      i++;
      continue;
    } else if (c == TEXT_PARAGRAPH_JUSTIFY) {
      paragraph_align = book_xml_css_style_utils::TextAlign::Justify;
      i++;
      continue;
    } else if (c == TEXT_SOFT_WRAP) {
      i++;
      continue;
    } else if (c == TEXT_LINK_START) {
      if (i + 1 < length) {
        active_link_href_id = (u16)buf[i + 1];
        link_active = active_link_href_id != 0;
        active_link_render_index = -1;
        i += 2;
      } else {
        i++;
      }
      continue;
    } else if (c == TEXT_LINK_END) {
      i++;
      link_active = false;
      active_link_href_id = 0;
      active_link_render_index = -1;
      ts->ClearTextColorOverride();
      continue;
    } else if (c == TEXT_RTL_LINE_PX) {
      if (i + 1 < length)
        rtl_line_px = buf[i + 1];
      // TEXT_RTL_LINE_PX is only ever emitted for RTL content, so its presence
      // implies RTL paragraph mode even when TEXT_PARAGRAPH_RTL is absent
      // (e.g. a paragraph that spans page boundaries: the continuation page
      // has RTL_LINE_PX tokens but no leading PARAGRAPH_RTL token).
      rtl_paragraph = true;
      // This token always begins a new RTL line. Reset linebegan so the
      // RTL_ALIGN check fires for the first glyph of this line, even when
      // ts->linebegan was left true by the previous page's draw loop.
      ts->linebegan = false;
#ifdef DSLIBRIS_DEBUG
      DBG_LOGF_CAT(ts->GetReporter(), DBG_LEVEL_DEBUG, DBG_CAT_LAYOUT,
                   "RTL token px=%u i=%u linebegan=%d rtl=%d",
                   (unsigned)rtl_line_px, (unsigned)i,
                   ts->linebegan ? 1 : 0, rtl_paragraph ? 1 : 0);
#endif
      i += 2;
      continue;
    } else if (c == TEXT_COLOR || c == TEXT_BG_COLOR) {
      if (i + 1 < length) {
        if (c == TEXT_COLOR)
          pub_color_arg = buf[i + 1];
        else
          pub_bg_arg = buf[i + 1];
        ResolvePublisherColors();
      }
      i += (i + 1 < length) ? 2 : 1;
      continue;
    } else if (c == TEXT_IMAGE_ALIGN) {
      if (i + 1 < length)
        next_image_align = (u8)buf[i + 1];
      i += (i + 1 < length) ? 2 : 1;
      continue;
    } else if (c == TEXT_IMAGE_AUTHOR_WIDTH) {
      if (i + 1 < length)
        next_image_author_width = (int)buf[i + 1];
      i += (i + 1 < length) ? 2 : 1;
      continue;
    } else if (c == '\n' || c == TEXT_SCREEN_BREAK) {
      // The paginator counts a full line even when it wraps just after a
      // superscript or subscript opens, so advance by the base size.
      const bool in_script = script_saved_pixelsize != 0;
      if (in_script)
        ts->SetPixelSize(script_saved_pixelsize);
      bool more = true;
      if (c == '\n')
        more = DrawNewLine();
      else
        DrawScreenBreak();
      if (in_script)
        ts->SetPixelSize(ScriptPixelSize(script_saved_pixelsize));
      if (!more)
        break;
    } else if (c == TEXT_LINE_START_X) {
      if (i + 1 < length) {
        const int x =
            std::max(0, std::min((int)buf[i + 1], ts->LogicalWidth()));
        ts->SetPen((u16)x, ts->GetPenY());
      }
      ts->linebegan = false;
      i += (i + 1 < length) ? 2 : 1;
      continue;
    } else if (ApplyFontFaceToken(ts, c, &mono)) {
      i++;
    } else if (c == TEXT_UNDERLINE_ON) {
      i++;
      underline = true;
      underline_style = UNDERLINE_STYLE_SOLID;
    } else if (c == TEXT_UNDERLINE_OFF) {
      i++;
      underline = false;
      underline_style = UNDERLINE_STYLE_SOLID;
    } else if (c == TEXT_UNDERLINE_STYLE) {
      if (i + 1 < length)
        underline_style = (u8)buf[i + 1];
      i += (i + 1 < length) ? 2 : 1;
    } else if (c == TEXT_FONT_SIZE) {
      if (i + 1 < length) {
        const u8 size = (u8)buf[i + 1];
        if (superscript || subscript) {
          // A size change inside an open script span (e.g. CSS font-size
          // restore emitted before SCRIPT_OFF) redefines the base to restore.
          script_saved_pixelsize = size;
          ts->SetPixelSize(size);
          script_normal_height = ts->GetHeight();
          ts->SetPixelSize(ScriptPixelSize(size));
        } else {
          ts->SetPixelSize(size);
        }
      }
      i += (i + 1 < length) ? 2 : 1;
    } else if (c == TEXT_OVERLINE_ON) {
      i++;
      overline = true;
    } else if (c == TEXT_OVERLINE_OFF) {
      i++;
      overline = false;
    } else if (c == TEXT_STRIKETHROUGH_ON) {
      i++;
      strikethrough = true;
    } else if (c == TEXT_STRIKETHROUGH_OFF) {
      i++;
      strikethrough = false;
    } else if (c == TEXT_SUPERSCRIPT_ON) {
      i++;
      superscript = true;
      subscript = false;
      if (script_saved_pixelsize == 0) {
        // Already inside a script span: keep the original base size.
        script_normal_height = ts->GetHeight();
        script_saved_pixelsize = ts->GetPixelSize();
      }
      ts->SetPixelSize(ScriptPixelSize(script_saved_pixelsize));
    } else if (c == TEXT_SUPERSCRIPT_OFF) {
      i++;
      superscript = false;
      if (script_saved_pixelsize != 0)
        ts->SetPixelSize(script_saved_pixelsize);
      script_normal_height = 0;
      script_saved_pixelsize = 0;
    } else if (c == TEXT_SUBSCRIPT_ON) {
      i++;
      subscript = true;
      superscript = false;
      if (script_saved_pixelsize == 0) {
        // Already inside a script span: keep the original base size.
        script_normal_height = ts->GetHeight();
        script_saved_pixelsize = ts->GetPixelSize();
      }
      ts->SetPixelSize(ScriptPixelSize(script_saved_pixelsize));
    } else if (c == TEXT_SUBSCRIPT_OFF) {
      i++;
      subscript = false;
      if (script_saved_pixelsize != 0)
        ts->SetPixelSize(script_saved_pixelsize);
      script_normal_height = 0;
      script_saved_pixelsize = 0;
    } else if (c == TEXT_PRE_ON) {
      i++;
      in_preformatted_block = true;
      ts->SetClipToContentEnabled(true);
    } else if (c == TEXT_PRE_OFF) {
      i++;
      in_preformatted_block = false;
      ts->SetClipToContentEnabled(saved_clip_to_content);
    } else if (c == TEXT_HR) {
      i++;
      const int x0 = ts->margin.left;
      const int x1 = ts->LogicalWidth() - ts->margin.right;
      // Draw the rule slightly below centre of the line box so it sits between
      // the preceding and following text rather than within the ascender zone.
      const int y = std::max(ts->margin.top,
                             ts->GetPenY() - std::max(1, ts->GetHeight() / 3));
      ts->ClearTextColorOverride();
      ts->FillRect(x0, y, x1, y + 1, ts->GetFgColor());
      if (!ts->PrintNewLine()) {
        // Screen 0 is full; advance to screen 1 so that any content the
        // parser placed there is actually rendered, rather than stopping here.
        if (!AdvanceToNextScreen())
          break;
      }
      ts->linebegan = false;
    } else if (c == TEXT_HR_BOUNDS) {
      i++;
      const int x0 = (i < length) ? (int)buf[i++] : ts->margin.left;
      const int x1 = (i < length) ? (int)buf[i++]
                                   : ts->LogicalWidth() - ts->margin.right;
      const int y = std::max(ts->margin.top,
                             ts->GetPenY() - std::max(1, ts->GetHeight() / 3));
      ts->ClearTextColorOverride();
      ts->FillRect(x0, y, x1, y + 1, ts->GetFgColor());
      if (!ts->PrintNewLine()) {
        if (!AdvanceToNextScreen())
          break;
      }
      ts->linebegan = false;
    } else if (c == TEXT_IMAGE_CONTEXT_DEFAULT) {
      i++;
      next_image_context = INLINE_IMAGE_CONTEXT_DEFAULT;
    } else if (c == TEXT_IMAGE_LEADING_PARAGRAPH) {
      i++;
      next_image_context = INLINE_IMAGE_CONTEXT_LEADING_PARAGRAPH;
    } else if (c == TEXT_IMAGE_FIGURE_WITH_CAPTION) {
      i++;
      next_image_context = INLINE_IMAGE_CONTEXT_FIGURE_WITH_CAPTION;
    } else if (c == TEXT_IMAGE) {
      if (!DrawInlineImage())
        break;
    } else {
      DrawGlyph(c);
    }
  }
}

bool Page::DrawState::DrawNewLine() {
  line_alignment_pending = true;
  // line break, page breaking if necessary
  FlushRenderLine("newline-before");
  i++;
  next_image_context = INLINE_IMAGE_CONTEXT_DEFAULT;
  next_image_align = 0;
  next_image_author_width = 0;

  // A newline after a rule (or an empty block) does not move the pen.
  // Checking for overflow anyway can abandon the rest of this page's
  // buffer, including a heading that still fits on the current line.
  if (!ts->linebegan)
    return true;

  const text_render_layout_utils::ReadingScreenMetrics metrics =
      CurrentReadingMetrics();
  int maxHeight = metrics.max_height;
  // currentBottomMargin includes the 8px footer guard: used only for the
  // overflow threshold check, NOT written back to ts->margin.bottom so the
  // renderer's pixel clip remains at the unguarded boundary.
  int currentBottomMargin = metrics.bottom_margin;
  if (!text_render_layout_utils::HasRoomForFollowingLine(
          ts->GetPenY(), ts->GetHeight(), ts->linespacing, maxHeight,
          currentBottomMargin)) {
    // Move to second page
    const int next_y =
        ts->GetPenY() + ts->GetHeight() + ts->linespacing;
    if (text_render_layout_utils::CurrentLineFitsScreen(
            next_y, ts->GetHeight(), ts->linespacing, maxHeight,
            currentBottomMargin) && ts->linebegan) {
      ts->PrintNewLine();
    } else if (ts->GetScreen() == first_screen &&
               RowEndsAtScreenBreak(buf, length, i) &&
               next_y <= ts->LogicalHeight() - first_render_bottom_margin) {
      // The paginator fitted this row on the first screen: its SCREEN_BREAK
      // follows before any further newline. It lies in the paginator's extra
      // overflow guard, still inside the renderer's own pixel clip (which
      // keeps the HUD strip clear), so keep it here instead of moving it to
      // the second screen, where the break would leave the renderer a row
      // behind the paginator.
      ts->PrintNewLine();
    } else if (ts->GetScreen() == first_screen) {
#ifdef OFFSCREEN
      ts->SetScreen(second_screen);
      ts->CopyScreen(ts->offscreen, ts->screen);
      ts->SetScreen(ts->offscreen);
#else
      ts->SetScreen(second_screen);
#endif
      on_first_screen = false;
      ts->margin.bottom = second_render_bottom_margin;
#ifdef OFFSCREEN
      if (book) {
        if (ts->GetScreen() == ts->screenright)
          book->DrawBottomGradientBackground();
        else
          book->DrawTopGradientBackground();
        ts->MarkScreenDirty(ts->GetScreen());
      } else {
        ts->ClearScreen();
      }
#endif
      // BeginDrawing already cleared both physical page buffers.
      ts->InitPen();
      ts->linebegan = false;
    } else
    {
      // A page that ends in a newline reaches here with nothing left.
      if (i < length)
        DBG_LOGF_CAT(ts->GetReporter(), DBG_LEVEL_WARN, DBG_CAT_LAYOUT,
                     "Page::Draw: second screen full at token %u of %u; "
                     "remaining text dropped",
                     (unsigned)i, (unsigned)length);
      return false;
    }
  } else if (ts->linebegan) {
    ts->PrintNewLine();
  }
  return true;
}

void Page::DrawState::DrawScreenBreak() {
  line_alignment_pending = true;
  FlushRenderLine("screen-break-before");
  i++;
  // Forced screen break emitted by ForcePageBreak (CSS page-break-before)
  // or by advance_page_overflow during block image layout.
  // On the first screen: advance to second screen so break-before content
  // starts at the top of screen=1 rather than continuing mid-screen=0.
  // On the second screen: if content already exists on the current line,
  // separate the following content instead of letting block text run on.
  if (on_first_screen) {
    AdvanceToNextScreen();
    // Lookahead: if a TEXT_FONT_SIZE token immediately follows this break,
    // the enclosing font-size element is about to restore a smaller font.
    // InitPen() used the inflated lineheight; correct pen.y to the restore
    // font's proportional lineheight to avoid an artificial top gap.
    if (i + 1 < length && buf[i] == TEXT_FONT_SIZE) {
      const u8 restore_px = (u8)buf[i + 1];
      const int cur_lh = (int)ts->GetHeight();
      const int cur_px = (int)ts->GetPixelSize();
      if (cur_px > 0 && restore_px > 0 && (int)restore_px < cur_px) {
        const int restore_lh =
            ((int)restore_px * cur_lh + cur_px / 2) / cur_px;
        ts->SetPen(ts->margin.left,
                   (u16)(ts->margin.top + restore_lh));
      }
    }
  } else if (ts->linebegan)
    ts->PrintNewLine();
}

bool Page::DrawState::DrawInlineImage() {
  if (i + 1 < length) {
    const u32 image_token = i;
    u16 image_id = (u16)buf[i + 1];
    i += 2;

    InlineImageLayoutPlan image_plan{};
    int current_screen = on_first_screen ? 0 : 1;
    const InlineImageContext image_context = next_image_context;
    const int image_author_width = next_image_author_width;
    // linebegan stays set across newlines here but not in the paginator: the
    // picture must be planned as the paginator planned it.
    const bool line_began = ts->linebegan && !line_alignment_pending;
    book->PlanInlineImageLayout(ts, image_id, current_screen, ts->GetPenX(),
                                ts->GetPenY(), line_began, image_context,
                                &image_plan, image_author_width);
    if (next_image_align != 0)
      ApplyFloatImageLayoutOverride(&image_plan, line_began, ts->linespacing);
    next_image_context = INLINE_IMAGE_CONTEXT_DEFAULT;
    next_image_author_width = 0;

    if (image_plan.advance_before) {
      if (!AdvanceToNextScreen()) {
        return false;
      }
      current_screen = on_first_screen ? 0 : 1;
    }
    if (image_plan.line_break_before && ts->linebegan) {
      if (!ts->PrintNewLine()) {
        return false;
      }
      ts->linebegan = false;
    }

#if defined(DSLIBRIS_DEBUG) && PAGE_RENDER_TRACE
    const int image_plan_screen = current_screen;
    const int image_plan_pen_x = (int)ts->GetPenX();
    const int image_plan_pen_y = (int)ts->GetPenY();
    DBG_LOGF_CAT(
        ts->GetReporter(), DBG_LEVEL_DEBUG, DBG_CAT_EPUB,
        "LINETRACE render image-plan id=%u scr=%d pen=(%d,%d) mode=%d draw=%dx%d vspace=%d advance_before=%d line_break_before=%d linebegan=%d context=%d author_w=%d align=%d",
        (unsigned)image_id, image_plan_screen, image_plan_pen_x,
        image_plan_pen_y, (int)image_plan.mode, image_plan.draw_width,
        image_plan.draw_height, image_plan.vertical_space_after_draw,
        image_plan.advance_before ? 1 : 0,
        image_plan.line_break_before ? 1 : 0, ts->linebegan ? 1 : 0,
        (int)image_context, image_author_width, (int)next_image_align);
#endif

    if (image_plan.mode == INLINE_IMAGE_LAYOUT_INLINE &&
        (!ts->linebegan || line_alignment_pending) &&
        (paragraph_align == book_xml_css_style_utils::TextAlign::Center ||
         paragraph_align == book_xml_css_style_utils::TextAlign::Right)) {
      ts->SetPen((u16)page_alignment_utils::ComputeAlignedLineStartX(
                     ts->margin.left, ts->margin.right, ts->GetPenX(),
                     ts->LogicalWidth(), image_plan.draw_width,
                     (int)paragraph_align),
                 ts->GetPenY());
    }

#if defined(DSLIBRIS_DEBUG) && PAGE_RENDER_TRACE
    const int image_pen_x = (int)ts->GetPenX();
#endif
    const u8 draw_image_align =
        image_plan.mode == INLINE_IMAGE_LAYOUT_BAND
            ? page_alignment_utils::ResolveBandImageAlignMode(
                  next_image_align, (int)paragraph_align)
            : next_image_align;
    InlineImageDrawBounds image_bounds{};
    const bool image_drawn =
        book->DrawInlineImage(ts, image_id, &image_plan, current_screen,
                              draw_image_align, &image_bounds);
#if defined(DSLIBRIS_DEBUG) && PAGE_RENDER_TRACE
    DBG_LOGF_CAT(
        ts->GetReporter(), DBG_LEVEL_DEBUG, DBG_CAT_EPUB,
        "LINETRACE render image-draw id=%u scr=%d pen_before=(%d,%d) draw=%dx%d drawn=%d align=%d",
        (unsigned)image_id, current_screen, image_pen_x,
        (int)ts->GetPenY(), image_plan.draw_width,
        image_plan.draw_height, image_drawn ? 1 : 0,
        (int)draw_image_align);
#endif
    // An image is one target, even inside a link. Text on either side
    // remains independently selectable, and repeated resources keep their
    // occurrence identity in the page token stream.
    active_link_render_index = -1;
    if (image_drawn && image_bounds.x1 > image_bounds.x0 &&
        image_bounds.y1 > image_bounds.y0) {
      SelectableRenderEntry entry{};
      entry.kind = IMAGE;
      entry.image_id = image_id;
      entry.token_offset = image_token;
      entry.href_id = link_active ? active_link_href_id : 0;
      entry.screen_index = current_screen;
      entry.bounds = {image_bounds.x0, image_bounds.y0,
                      image_bounds.x1, image_bounds.y1};
      rendered_selectables_.push_back(entry);
    }

    bool stop_page_draw = false;
    switch (image_plan.mode) {
    case INLINE_IMAGE_LAYOUT_INLINE:
      line_alignment_pending = false;
      ts->SetPen(ts->GetPenX() + image_plan.draw_width + ts->GetAdvance(' '),
                 ts->GetPenY());
      ts->linebegan = true;
      break;

    case INLINE_IMAGE_LAYOUT_BAND:
      // Band images occupy a vertical block; normal text continues below.
      ts->SetPen(ts->margin.left,
                 ts->GetPenY() + image_plan.vertical_space_after_draw);
      ts->linebegan = false;
      {
        const text_render_layout_utils::ReadingScreenMetrics metrics =
            CurrentReadingMetrics();
        if (text_render_layout_utils::ShouldAdvanceAfterBandImage(
                ts->GetPenY(), metrics.max_height,
                metrics.bottom_margin)) {
          if (!AdvanceToNextScreen()) {
            stop_page_draw = true;
          }
        }
      }
      break;

    case INLINE_IMAGE_LAYOUT_PAGE:
    default:
      if (!AdvanceToNextScreen()) {
        stop_page_draw = true;
      }
      ts->linebegan = false;
      break;
    }
    if (stop_page_draw)
      return false;
#if defined(DSLIBRIS_DEBUG) && PAGE_RENDER_TRACE
    DBG_LOGF_CAT(
        ts->GetReporter(), DBG_LEVEL_DEBUG, DBG_CAT_EPUB,
        "LINETRACE render image-after id=%u scr=%d pen_after=(%d,%d) linebegan=%d mode=%d delta_y=%d",
        (unsigned)image_id, on_first_screen ? 0 : 1,
        (int)ts->GetPenX(), (int)ts->GetPenY(),
        ts->linebegan ? 1 : 0, (int)image_plan.mode,
        (int)ts->GetPenY() - image_plan_pen_y);
#endif
    next_image_align = 0;
    next_image_author_width = 0;
  } else {
    i++;
    next_image_context = INLINE_IMAGE_CONTEXT_DEFAULT;
    next_image_align = 0;
    next_image_author_width = 0;
  }
  return true;
}

int Page::DrawState::MeasureAlignedWidth() {
  AlignedLineWidthCache &cache = aligned_line_width_cache;
  const unsigned int revision = book ? book->GetLayoutRevision() : 0;
  cache.Prepare(page_owner, ts, revision);
  const size_t offset = (size_t)(i - 1);
  const u8 pixel_size = ts->GetPixelSize();
  const u8 style = (ts->bold ? 1 : 0) | (ts->italic ? 2 : 0) | (mono ? 4 : 0);
  for (size_t entry = 0; entry < cache.count; ++entry) {
    const AlignedLineWidthCache::Entry &cached = cache.entries[entry];
    if (cached.offset == offset && cached.pixel_size == pixel_size &&
        cached.style == style)
      return cached.width;
  }
  auto measure_fn = [](u32 codepoint, unsigned char glyph_style,
                       void *ctx) -> int {
    return ((Text *)ctx)->GetAdvance(codepoint, glyph_style);
  };
  const int width = page_alignment_utils::MeasureAlignedLineWidth(
      buf, length, offset, ts->bold, ts->italic, mono, measure_fn, ts);
  // Measuring can lazily load a face and change the font revision.
  cache.Prepare(page_owner, ts, revision);
  if (cache.count < AlignedLineWidthCache::kMaxEntries) {
    AlignedLineWidthCache::Entry entry = {offset, width, pixel_size, style};
    cache.entries[cache.count++] = entry;
  }
  return width;
}

void Page::DrawState::PrepareJustifiedLine() {
  auto measure_fn = [](u32 codepoint, unsigned char glyph_style,
                       void *ctx) -> int {
    return ((Text *)ctx)->GetAdvance(codepoint, glyph_style);
  };
  const page_alignment_utils::JustifyLineScan scan =
      page_alignment_utils::ScanJustifyLine(buf, length, (size_t)(i - 1),
                                            ts->bold, ts->italic, mono,
                                            measure_fn, ts);
  if (!scan.justifiable)
    return;
  // Same right edge the parser wraps at (2px guard), measured from the pen so
  // indented first lines are justified from their own start.
  const int available =
      ts->LogicalWidth() - ts->margin.right - 2 - (int)ts->GetPenX();
  // No stretch cap: dropping a soft-wrapped line back to left alignment
  // leaves ragged lines in the middle of the paragraph, which narrow columns
  // (vertical reading, nested publisher margins) hit constantly (#195).
  int base = 0, remainder = 0;
  if (!page_alignment_utils::ComputeJustifySpacing(scan.width, available,
                                                   scan.gaps, 0, &base,
                                                   &remainder))
    return;
  justify_line_active = true;
  justify_gaps = scan.gaps;
  justify_base = base;
  justify_remainder = remainder;
  justify_gap_index = 0;
}

void Page::DrawState::AlignGlyph() {
  if (!ts->linebegan || line_alignment_pending)
    justify_line_active = false;
  const u8 script_size = ts->GetPixelSize();
  const bool at_text_size =
      (superscript || subscript) && script_saved_pixelsize != 0 && book &&
      book->measure_lines_at_text_size &&
      (!ts->linebegan || line_alignment_pending);
  if (at_text_size)
    ts->SetPixelSize(script_saved_pixelsize);
  if (rtl_paragraph && !ts->linebegan) {
    int line_width;
    if (rtl_line_px > 0) {
      // Use the parse-time pixel width stored by TEXT_RTL_LINE_PX. This
      // avoids render-time font measurement for Arabic presentation forms,
      // which can return notdef advances when fallback fonts are involved.
      line_width = (int)rtl_line_px;
      rtl_line_px = 0;
    } else {
      // Fallback: re-measure by scanning forward (used for LTR text in
      // mixed paragraphs or legacy page buffers without the token).
      auto rtl_measure_fn = [](u32 codepoint, unsigned char style,
                               void *ctx) -> int {
        return ((Text *)ctx)->GetAdvance(codepoint, style);
      };
      const int rtl_available =
          ts->LogicalWidth() - ts->margin.left - ts->margin.right;
      line_width = page_alignment_utils::MeasureAlignedLineWidth(
          buf, length, (size_t)(i - 1), ts->bold, ts->italic, mono,
          rtl_measure_fn, ts);
      if (line_width > rtl_available) {
        line_width = page_alignment_utils::MeasureFirstVisualLineWidth(
            buf, length, (size_t)(i - 1), ts->bold, ts->italic, mono,
            rtl_available, rtl_measure_fn, ts);
      }
    }
    int right_edge = ts->LogicalWidth() - ts->margin.right;
    int rtl_x = text_render_layout_utils::ComputeRtlLineStartX(
        ts->margin.left, right_edge, line_width);
#ifdef DSLIBRIS_DEBUG
    DBG_LOGF_CAT(
        ts->GetReporter(), DBG_LEVEL_DEBUG, DBG_CAT_LAYOUT,
        "RTL line anchor width=%d right=%d start_x=%d clip=[%d,%d) y=%d side=%s",
        line_width, right_edge, rtl_x, (int)ts->margin.left, right_edge,
        (int)ts->GetPenY(), on_first_screen ? "first" : "second");
#endif
    ts->SetPen((u16)rtl_x, ts->GetPenY());
  } else if ((!ts->linebegan || line_alignment_pending) &&
             (paragraph_align == book_xml_css_style_utils::TextAlign::Center ||
              paragraph_align == book_xml_css_style_utils::TextAlign::Right)) {
    const int line_width = MeasureAlignedWidth();
    ts->SetPen((u16)page_alignment_utils::ComputeAlignedLineStartX(
                   ts->margin.left, ts->margin.right, ts->GetPenX(),
                   ts->LogicalWidth(), line_width,
                   (int)paragraph_align),
               ts->GetPenY());
  } else if ((!ts->linebegan || line_alignment_pending) &&
             paragraph_align == book_xml_css_style_utils::TextAlign::Justify &&
             !rtl_paragraph && !in_preformatted_block) {
    PrepareJustifiedLine();
  }
  if (at_text_size)
    ts->SetPixelSize(script_size);
}

void Page::DrawState::ResolvePublisherColors() {
  if (!pub_color_arg && !pub_bg_arg) {
    pub_colors = {false, 0, false, 0};
    return;
  }
  ts->ClearTextColorOverride();
  pub_colors = publisher_color_utils::Resolve(pub_color_arg, pub_bg_arg,
                                              ts->GetBgColor(),
                                              ts->GetFgColor());
}

void Page::DrawState::DrawGlyph(u32 c) {
  i++;
  next_image_context = INLINE_IMAGE_CONTEXT_DEFAULT;

  AlignGlyph();

  line_alignment_pending = false;
  const int glyph_x0 = (int)ts->GetPenX();
  const int base_pen_y = (int)ts->GetPenY();
  AppendRenderChar(c);
  if (link_active)
    ts->SetTextColorOverride(LinkTextColor(ts));
  else if (pub_colors.glyph_override)
    ts->SetTextColorOverride(pub_colors.glyph_color);
  else
    ts->ClearTextColorOverride();
  if (superscript || subscript) {
    const int ref_h = script_normal_height > 0 ? script_normal_height
                                                : ts->GetHeight();
    const int y_offset =
        superscript ? -std::max(2, ref_h / 3)
                    : std::max(2, ref_h / 4);
    const int shifted_y = std::max(0, base_pen_y + y_offset);
    ts->SetPen((u16)glyph_x0, (u16)shifted_y);
  }
  if (pub_colors.bar_active) {
    // Inline background: fill the glyph cell (advance x line box, the same
    // vertical extent as search highlights) before the glyph is drawn.
    int bar_w = (int)ts->GetAdvance(c, ResolveGlyphStyle(ts, mono));
    if (justify_line_active && c == ' ' && justify_gap_index < justify_gaps)
      bar_w += justify_base + (justify_gap_index < justify_remainder ? 1 : 0);
    const int bar_y0 = std::max(0, (int)ts->GetPenY() - ts->GetHeight());
    const int bar_y1 = (int)ts->GetPenY() + 2;
    if (bar_w > 0 && bar_y1 > bar_y0)
      ts->FillRect((u16)glyph_x0, (u16)bar_y0, (u16)(glyph_x0 + bar_w),
                   (u16)bar_y1, pub_colors.bar_color);
  }
  PrintStyledGlyph(ts, c, mono);
  if (justify_line_active && c == ' ' && justify_gap_index < justify_gaps) {
    const int extra =
        justify_base + (justify_gap_index < justify_remainder ? 1 : 0);
    ++justify_gap_index;
    if (extra > 0)
      ts->SetPen((u16)((int)ts->GetPenX() + extra), ts->GetPenY());
  }

  const int glyph_x1 = (int)ts->GetPenX();
  if (highlight && (uint32_t)(i - 1) >= highlight->begin &&
      (uint32_t)(i - 1) < highlight->end &&
      glyph_x1 > glyph_x0) {
    if (search_rects.empty() || search_rects.back().screen != ts->GetScreen() ||
        search_rects.back().baseline != base_pen_y) {
      SearchRect rect = {{0, 0, 0, 0}, ts->GetScreen(), base_pen_y};
      search_rects.push_back(rect);
    }
    ExpandLinkBounds(&search_rects.back().bounds, glyph_x0,
                     (int)ts->GetPenY() - ts->GetHeight(), glyph_x1,
                     (int)ts->GetPenY() + 2);
  }
  if (link_active && glyph_x1 > glyph_x0) {
    const u8 screen_index = on_first_screen ? 0 : 1;
    if (active_link_render_index < 0 ||
        rendered_selectables_[(size_t)active_link_render_index].screen_index != screen_index) {
      SelectableRenderEntry entry{};
      entry.kind = TEXT_LINK;
      entry.href_id = active_link_href_id;
      entry.token_offset = i - 1;
      entry.screen_index = screen_index;
      rendered_selectables_.push_back(entry);
      active_link_render_index = (int)rendered_selectables_.size() - 1;
    }
    SelectableRenderEntry &entry = rendered_selectables_[(size_t)active_link_render_index];
    ExpandLinkBounds(&entry.bounds, glyph_x0, base_pen_y - ts->GetHeight(),
                     glyph_x1, base_pen_y + 2);
  }
  if (superscript || subscript) {
    ts->SetPen((u16)glyph_x1, (u16)base_pen_y);
  }
  DrawDecorations(glyph_x0, glyph_x1);

  ts->linebegan = true;
}

void Page::DrawState::DrawDecorations(int glyph_x0, int glyph_x1) {
  const int baseline_y = (int)ts->GetPenY();
  const u16 deco_color = ts->GetFgColor();
  if (glyph_x1 > glyph_x0) {
    if (overline) {
      const int y = baseline_y - ts->GetHeight() + 2;
      DrawSolidDecoration(ts, glyph_x0, glyph_x1, y, deco_color);
    }
    if (underline) {
      const int y = baseline_y + 1;
      DrawPatternedUnderline(ts, glyph_x0, glyph_x1, y, deco_color,
                             underline_style);
    }
    if (strikethrough) {
      const int y = baseline_y - std::max(2, ts->GetHeight() / 3);
      if (y >= 0)
        ts->FillRect((u16)glyph_x0, (u16)y, (u16)glyph_x1, (u16)(y + 1),
                     deco_color);
    }
  }

}

void Page::DrawState::DrawHighlights() {
  if (book) {
    const int focused_index = book->GetFocusedInlineLinkIndex();
    if (focused_index >= 0 &&
        focused_index < (int)rendered_selectables_.size()) {
      const SelectableRenderEntry &entry =
          rendered_selectables_[(size_t)focused_index];
      if (inline_link_utils::IsValidRect(entry.bounds)) {
        u16 *saved_screen = ts->GetScreen();
        u16 *target = (entry.screen_index == 0) ? first_screen : second_screen;
        ts->SetScreen(target);
        const int x0 = std::max(0, entry.bounds.x0 - 1);
        const int y0 = std::max(0, entry.bounds.y0 - 1);
        const int x1 =
            std::min(ts->LogicalWidth(), entry.bounds.x1 + 1);
        const int max_y = ts->LogicalHeight();
        const int y1 = std::min(max_y, entry.bounds.y1 + 1);
        const u16 focus_color = 0xF800;
        ts->FillRect((u16)x0, (u16)y0, (u16)x1, (u16)(y0 + 1), focus_color);
        ts->FillRect((u16)x0, (u16)(y1 - 1), (u16)x1, (u16)y1, focus_color);
        ts->FillRect((u16)x0, (u16)y0, (u16)(x0 + 1), (u16)y1, focus_color);
        ts->FillRect((u16)(x1 - 1), (u16)y0, (u16)x1, (u16)y1, focus_color);
        ts->SetScreen(saved_screen);
      }
    }
  }
  u16 *search_saved_screen = ts->GetScreen();
  for (size_t r = 0; r < search_rects.size(); ++r) {
    const SearchRect &rect = search_rects[r];
    ts->SetScreen(rect.screen);
    const int x0 = std::max(0, rect.bounds.x0 - 1);
    const int y0 = std::max(0, rect.bounds.y0 - 1);
    const int x1 = std::min(ts->LogicalWidth(), rect.bounds.x1 + 1);
    const int y1 = std::min(ts->LogicalHeight(), rect.bounds.y1 + 1);
    if (x1 > x0 && y1 > y0)
      ts->DrawRect(x0, y0, x1, y1, ts->GetFgColor());
  }
  ts->SetScreen(search_saved_screen);
}

void Page::Draw(Text *ts, const Highlight *highlight, int position_override) {
  PERF_TURN_COUNT(draws);
  PERF_TURN_SCOPE(kDraw);
  DrawState draw(*this, ts, highlight);
  {
    PERF_TURN_SCOPE(kBegin);
    draw.BeginDrawing();
  }
  {
    PERF_TURN_SCOPE(kTokens);
    draw.DrawTokens();
  }
  cached_inline_link_count_ = (int)rendered_selectables_.size();
  draw.FlushRenderLine("page-end");
  if (draw.in_preformatted_block)
    ts->SetClipToContentEnabled(draw.saved_clip_to_content);
  ts->ClearTextColorOverride();
  {
    PERF_TURN_SCOPE(kHighNum);
    draw.DrawHighlights();
    ts->SetPixelSize(draw.saved_pixel_size);
    // Landscape shows the page number in the status HUD instead.
    if (!orientation_utils::IsLandscape(draw.orientation))
      DrawNumber(ts, draw.second_screen, position_override);
  }
#ifdef OFFSCREEN
  ts->SetScreen(draw.second_screen);
  ts->CopyScreen(ts->offscreen, ts->screen);
  ts->SetScreen(draw.pushscreen);
#endif
  ts->SetAutoWrapEnabled(draw.saved_auto_wrap);
  ts->SetClipToContentEnabled(draw.saved_clip_to_content);
  ts->SetPixelSize(draw.saved_pixel_size);
  ts->margin.bottom = draw.savedBottomMargin;
}

Page::GlyphWarmStatus Page::WarmGlyphs(Text *ts, GlyphWarmCursor *cur,
                                       u64 deadline_ms,
                                       unsigned max_new_glyphs) {
  if (!ts || !cur || !buf)
    return WARM_ABORTED;
  // Mirrors the token walk of DrawState::DrawTokens for everything that
  // changes which face/size a glyph uses, or consumes an argument word.
  const u8 base_pixel_size = ts->GetPixelSize();
  const bool saved_bold = ts->bold, saved_italic = ts->italic;
  if (!cur->started) {
    cur->started = true;
    cur->pixel_size = base_pixel_size;
    ts->bold = ts->italic = false;
  }
  ts->bold = cur->bold;
  ts->italic = cur->italic;
  ts->SetPixelSize(cur->pixel_size);
  GlyphWarmStatus status = WARM_MORE;
  unsigned tick = 0;
  int &i = cur->i;
  while (i < length) {
    if ((++tick & 31u) == 0 && (u64)osGetTime() >= deadline_ms)
      break;
    const u32 c = buf[i];
    const bool has_arg = i + 1 < length;
    if (c == TEXT_LINK_START || c == TEXT_RTL_LINE_PX || c == TEXT_COLOR ||
        c == TEXT_BG_COLOR || c == TEXT_IMAGE_ALIGN ||
        c == TEXT_IMAGE_AUTHOR_WIDTH || c == TEXT_LINE_START_X ||
        c == TEXT_UNDERLINE_STYLE || c == TEXT_IMAGE) {
      i += has_arg ? 2 : 1;
    } else if (c == TEXT_HR_BOUNDS) {
      i += 1;
      if (i < length) i++;
      if (i < length) i++;
    } else if (c == TEXT_FONT_SIZE) {
      if (has_arg) {
        const u8 size = (u8)buf[i + 1];
        if (cur->superscript || cur->subscript) {
          cur->script_saved_pixel_size = size;
          ts->SetPixelSize(ScriptPixelSize(size));
        } else {
          ts->SetPixelSize(size);
        }
      }
      i += has_arg ? 2 : 1;
    } else if (ApplyFontFaceToken(ts, c, &cur->mono)) {
      i++;
    } else if (c == TEXT_SUPERSCRIPT_ON || c == TEXT_SUBSCRIPT_ON) {
      i++;
      cur->superscript = c == TEXT_SUPERSCRIPT_ON;
      cur->subscript = !cur->superscript;
      if (cur->script_saved_pixel_size == 0)
        cur->script_saved_pixel_size = ts->GetPixelSize();
      ts->SetPixelSize(ScriptPixelSize(cur->script_saved_pixel_size));
    } else if (c == TEXT_SUPERSCRIPT_OFF || c == TEXT_SUBSCRIPT_OFF) {
      i++;
      cur->superscript = cur->subscript = false;
      if (cur->script_saved_pixel_size != 0)
        ts->SetPixelSize(cur->script_saved_pixel_size);
      cur->script_saved_pixel_size = 0;
    } else if (c == TEXT_PARAGRAPH_RTL || c == TEXT_PARAGRAPH_LTR ||
               c == TEXT_PARAGRAPH_LEFT || c == TEXT_PARAGRAPH_CENTER ||
               c == TEXT_PARAGRAPH_RIGHT || c == TEXT_PARAGRAPH_JUSTIFY ||
               c == TEXT_SOFT_WRAP || c == TEXT_LINK_END || c == '\n' ||
               c == TEXT_SCREEN_BREAK || c == TEXT_UNDERLINE_ON ||
               c == TEXT_UNDERLINE_OFF || c == TEXT_OVERLINE_ON ||
               c == TEXT_OVERLINE_OFF || c == TEXT_STRIKETHROUGH_ON ||
               c == TEXT_STRIKETHROUGH_OFF || c == TEXT_PRE_ON ||
               c == TEXT_PRE_OFF || c == TEXT_HR ||
               c == TEXT_IMAGE_CONTEXT_DEFAULT ||
               c == TEXT_IMAGE_LEADING_PARAGRAPH ||
               c == TEXT_IMAGE_FIGURE_WITH_CAPTION) {
      i++;
    } else {
      i++;
      if (c == 0x00AD || c >= 0x110000u)
        continue; // invisible in PrintChar / out-of-range marker
      FT_Face face = ts->GetFace(ResolveGlyphStyle(ts, cur->mono));
      if (!face)
        continue;
      const bool inserted = ts->PrewarmGlyph(c, face);
      cur->glyph_calls++;
      if (inserted) {
        cur->new_glyphs++;
        if (cur->new_glyphs >= max_new_glyphs) {
          status = WARM_ABORTED;
          break;
        }
        if ((u64)osGetTime() >= deadline_ms)
          break;
      }
    }
  }
  if (status == WARM_MORE && i >= length)
    status = WARM_DONE;
  cur->bold = ts->bold;
  cur->italic = ts->italic;
  cur->pixel_size = ts->GetPixelSize();
  ts->bold = saved_bold;
  ts->italic = saved_italic;
  ts->SetPixelSize(base_pixel_size);
  return status;
}

void Page::DrawNumber(Text *ts, u16 *number_screen, int position) {
  //! Draw page number on current screen.
  char msg[64];

  // Find out if the page is bookmarked or not
  u16 pagecurrent = position >= 0 ? (u16)position : book->GetPosition();
  u16 pagecount = book->GetPageCount();
  const bool isBookmark =
      app_flow_utils::IsPageBookmarked(book->GetBookmarks(), pagecurrent);
  if (isBookmark) {
    if (pagecount == 1)
      snprintf((char *)msg, sizeof(msg), "[ %d* ]", pagecurrent + 1);
    else if (pagecurrent == 0)
      snprintf((char *)msg, sizeof(msg), "[ %d* >", pagecurrent + 1);
    else if (pagecurrent == pagecount - 1)
      snprintf((char *)msg, sizeof(msg), "< %d* ]", pagecurrent + 1);
    else
      snprintf((char *)msg, sizeof(msg), "< %d* >", pagecurrent + 1);
  } else {
    if (pagecount == 1)
      snprintf((char *)msg, sizeof(msg), "[ %d ]", pagecurrent + 1);
    else if (pagecurrent == 0)
      snprintf((char *)msg, sizeof(msg), "[ %d >", pagecurrent + 1);
    else if (pagecurrent == pagecount - 1)
      snprintf((char *)msg, sizeof(msg), "< %d ]", pagecurrent + 1);
    else
      snprintf((char *)msg, sizeof(msg), "< %d >", pagecurrent + 1);
  }

  // Position page number in horizontal proportion
  // to our current progress in the book.
  int stringwidth = ts->GetStringAdvance(msg);
  // Put it at the bottom-right corner of the second reading screen.
  int location = ts->LogicalWidth() - ts->margin.right - stringwidth - 4;

  // UI elements should not be clipped by page margins.
  int savedBottomMargin = ts->margin.bottom;
  ts->margin.bottom = 0;

  u16 *target = number_screen ? number_screen : ts->screenright;
  ts->SetScreen(target);
  const int baseline_y = (target == ts->screenleft) ? 390 : 310;
  ts->SetPen((u8)location, (u16)baseline_y);
  ts->PrintString(msg);
  ts->margin.bottom = savedBottomMargin;
}
