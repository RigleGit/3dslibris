/*

dslibris - an ebook reader for the Nintendo DS.

 Copyright (C) 2007-2025 Yoyodyne Research, ZLC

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

*/

/*
  3DS port modifications by Rigle (summary):
  - Extended parser state for multi-format book flows (EPUB/FB2/TXT/RTF/ODT).
  - Added compatibility helpers used by index/TOC heuristics.
  - Kept legacy parser behavior for dslibris content model compatibility.
*/

#include "parse.h"
#include "book/inline_image_layout.h"

#include <stdio.h>
#include <string.h>

#include "shared/text_token_constants.h"
#include "shared/text_token_utils.h"

bool iswhitespace(u32 c) {
  switch (c) {
  case ' ':
  case '\t':
  case '\n':
    return true;
  default:
    return false;
  }
}

void parse_reset_page_buffer(parsedata_t *data) {
  if (!data)
    return;
  // Page consumers use buflen; stale tokens beyond it are never published.
  data->buflen = 0;
  data->tail = BufferTail();
  data->paragraph_start = 0;
  data->search_events.clear();
  data->pagebuf_overflowed = false;
  data->pagebuf_overflow_bytes = 0;
}

const BufferTail &parse_buffer_tail(const parsedata_t *data) {
  BufferTail &tail = data->tail;
  if (tail.scanned > data->buflen)
    tail = BufferTail();
  while (tail.scanned < data->buflen) {
    const u32 token = data->buf[tail.scanned];
    const int words = 1 + (int)text_token_utils::PayloadWords(token);
    // Its arguments are not written yet.
    if (words > data->buflen - tail.scanned)
      break;
    tail.last = token;
    if (token != TEXT_COLOR && token != TEXT_BG_COLOR &&
        token != TEXT_FONT_SIZE && token != TEXT_PARAGRAPH_RTL &&
        token != TEXT_PARAGRAPH_LTR) {
      tail.content_before = tail.content;
      tail.content = token;
      tail.content_at = tail.scanned;
    }
    if (token == TEXT_FONT_SIZE) {
      tail.size = data->buf[tail.scanned + 1];
    } else if (token == '\n') {
      tail.line_breaks++;
    } else if (token == TEXT_SCREEN_BREAK || token == TEXT_HR ||
               token == TEXT_HR_BOUNDS ||
               (token == TEXT_IMAGE_PLAN &&
                (data->buf[tail.scanned + 1] & 3) !=
                    INLINE_IMAGE_LAYOUT_INLINE)) {
      tail.line_size = 0;
      tail.line_breaks = 0;
      tail.line_text = false;
    } else if (token > ' ' && !text_token_utils::IsLayoutToken(token)) {
      if (tail.line_breaks > 0)
        tail.line_size = 0;
      tail.line_breaks = 0;
      tail.line_text = true;
      if (tail.size > tail.line_size)
        tail.line_size = tail.size;
    }
    tail.scanned += words;
  }
  return tail;
}

bool parse_page_buffer_low(const parsedata_t *data, int line_width,
                           int space_advance) {
  // The most characters a line can hold, were they all as narrow as a space.
  const int chars = line_width / (space_advance > 0 ? space_advance : 1);
  // A whole line gets two words per such character, about four per letter:
  // highlighted code changes colour and weight every other letter. What is
  // left of an open line gets one. The 32 pay for the words around a line:
  // margins, the newline, the screen break, and a new page's style marks.
  const int needed = (data->linebegan ? chars : 2 * chars) + 32;
  return PAGEBUFSIZE - data->buflen < needed;
}

static void parse_note_page_buffer_overflow(parsedata_t *data, size_t bytes) {
  if (!data || bytes == 0)
    return;
  data->pagebuf_overflowed = true;
  data->pagebuf_overflow_bytes += bytes;
}

bool parse_append_page_byte(parsedata_t *data, u32 c) {
  if (!data)
    return false;
  if (data->buflen >= PAGEBUFSIZE) {
    parse_note_page_buffer_overflow(data, 1);
    return false;
  }
  data->buf[data->buflen++] = c;
  return true;
}

bool parse_append_page_byte_soft(parsedata_t *data, u32 c,
                                 parse_page_flush_fn flush_page, void *ctx) {
  if (!data)
    return false;
  if (parse_append_page_byte(data, c))
    return true;
  if (!flush_page || data->buflen <= 0)
    return false;
  if (!flush_page(data, ctx))
    return false;
  return parse_append_page_byte(data, c);
}

size_t parse_append_page_bytes(parsedata_t *data, const u32 *src, size_t len) {
  if (!data || !src || len == 0)
    return 0;
  if (data->buflen >= PAGEBUFSIZE) {
    parse_note_page_buffer_overflow(data, len);
    return 0;
  }

  const size_t available = (size_t)PAGEBUFSIZE - (size_t)data->buflen;
  const size_t written = (len < available) ? len : available;
  memcpy(data->buf + data->buflen, src, written * sizeof(u32));
  data->buflen += (int)written;
  if (written < len)
    parse_note_page_buffer_overflow(data, len - written);
  return written;
}

size_t parse_append_page_bytes_soft(parsedata_t *data, const u32 *src,
                                    size_t len,
                                    parse_page_flush_fn flush_page, void *ctx) {
  if (!data || !src || len == 0)
    return 0;

  const size_t available = (data->buflen >= PAGEBUFSIZE)
                               ? 0
                               : (size_t)PAGEBUFSIZE - (size_t)data->buflen;
  if (len <= available)
    return parse_append_page_bytes(data, src, len);

  if (!flush_page || data->buflen <= 0 || len > PAGEBUFSIZE)
    return parse_append_page_bytes(data, src, len);

  if (!flush_page(data, ctx))
    return parse_append_page_bytes(data, src, len);

  return parse_append_page_bytes(data, src, len);
}

bool parse_page_buffer_overflowed(const parsedata_t *data) {
  return data && data->pagebuf_overflowed;
}

void parse_init(parsedata_t *data) {
  data->stacksize = 0;
  data->stack_overflow = 0;
  data->overflow_hidden = 0;
  data->pos = 0;
  data->reporter = NULL;
  data->ts = NULL;
  data->book = NULL;
  data->prefs = NULL;
  data->screen = 0;
  data->spread_carry = NULL;
  data->pen.x = 0;
  data->pen.y = 0;
  data->linebegan = false;
  data->hyphen_streak = 0;
  data->preformatted_wrap_enabled = false;
  data->strip_leading_list_marker = false;
  data->in_paragraph = false;
  data->paragraph_has_content = false;
  data->paragraph_text_complete = false;
  data->paragraph_has_standalone_band_image = false;
  data->paragraph_has_decorative_band_image = false;
  data->last_block_was_standalone_band_image = false;
  data->text_transform_word_start = true;
  data->base_font_size_px = 0;
  data->css_px_baseline = 16;
  data->coalesce_text_segments = false;
  data->keep_punctuation_inside = false;
  data->inline_text_tail.clear();
  data->latin1_advance_cache_next_slot = 0;
  for (int slot = 0; slot < LATIN1_ADVANCE_CACHE_SLOTS; slot++) {
    data->latin1_advance_cache_style[slot] = 255;
    data->latin1_advance_cache_pixel_size[slot] = 255;
    for (int word = 0; word < 8; word++)
      data->latin1_advance_cache_valid[slot][word] = 0;
    for (int cp = 0; cp < 256; cp++)
      data->latin1_advance_cache[slot][cp] = 0;
  }
  data->bold = false;
  data->italic = false;
  data->underline = false;
  data->underline_style = UNDERLINE_STYLE_SOLID;
  data->overline = false;
  data->strikethrough = false;
  data->superscript = false;
  data->subscript = false;
  data->mono = false;
  data->emitted_color = 0;
  data->emitted_bg_color = 0;
  data->block_margin_left = 0;
  data->block_margin_right = 0;
  for (int i = 0; i < PARSE_MAX_OPEN_ELEMENTS; i++)
    data->elements[i] = ElementState();
  data->deferred_style_sync = false;
  data->deferred_target_bold = false;
  data->deferred_target_italic = false;
  data->deferred_target_underline = false;
  data->deferred_target_underline_style = UNDERLINE_STYLE_SOLID;
  data->deferred_target_overline = false;
  data->deferred_target_strikethrough = false;
  data->deferred_target_superscript = false;
  data->deferred_target_subscript = false;
  data->deferred_target_mono = false;
  data->table.in_header_section = false;
  data->table.in_caption = false;
  data->table.in_row = false;
  data->table.in_cell = false;
  data->table.cell_is_header = false;
  data->table.cell_is_row_header = false;
  data->table.caption_text.clear();
  data->table.cell_text.clear();
  data->table.header_cells.clear();
  data->table.row_cells.clear();
  data->table.row_header_flags.clear();
  data->table.body_rows.clear();
  data->table.body_row_header_flags.clear();
  data->docpath.clear();
  data->doc_title.clear();
  data->doc_heading.clear();
  data->doc_heading_complete = false;
  data->paragraph_text_indent = book_xml_css_style_utils::MarginTopResult();
  data->div_text_indent = book_xml_css_style_utils::MarginTopResult();
  data->body_text_indent = book_xml_css_style_utils::MarginTopResult();
  data->last_p.style.clear();
  data->last_h1.style.clear();
  data->last_h2.style.clear();
  data->last_h.style.clear();
  data->last_hr.style.clear();
  data->last_body.style.clear();
  data->last_p.klass.clear();
  data->last_h1.klass.clear();
  data->last_h2.klass.clear();
  data->last_h.klass.clear();
  data->last_hr.klass.clear();
  data->last_body.klass.clear();
  data->fb2.collecting_binary = false;
  data->fb2.binary_too_large = false;
  data->fb2.binary_id.clear();
  data->fb2.binary_data.clear();
  data->fb2.active = false;
  data->fb2.in_notes_body = false;
  data->fb2.section_depth = 0;
  data->fb2.title_depth = 0;
  data->fb2.title_capture_depth = 0;
  for (int i = 0; i < 32; i++)
    data->fb2.section_has_chapter[i] = false;
  data->fb2.title_text.clear();
  data->perf_chardata_ms = 0;
  data->perf_chardata_calls = 0;
  data->perf_element_ms = 0;
  data->perf_element_calls = 0;
  data->perf_flush_ms = 0;
  data->perf_flush_calls = 0;
  data->perf_inline_images = 0;
  data->perf_page_overflows = 0;
  data->pending.line_break = false;
  data->pending.blank_lines = 0;
  data->pending.reason = NULL;
  data->pending.from_css = false;
  data->pending.advance_ok = false;
  data->pending.suppress_only = false;
  data->current_screen_has_drawable_content = false;
  parse_reset_page_buffer(data);
  data->status = 0;
  data->totalbytes = 0;
  data->pagecount = 0;
}

void parse_error(XML_Parser p, char *msg) {
  snprintf(msg, 128, "%d:%d: %s\n", (int)XML_GetCurrentLineNumber(p),
           (int)XML_GetCurrentColumnNumber(p),
           XML_ErrorString(XML_GetErrorCode(p)));
}

void parse_push(parsedata_t *data, context_t context) {
  if (data->stacksize < PARSE_MAX_OPEN_ELEMENTS) {
    ElementState &element = data->elements[data->stacksize++];
    element = ElementState();
    element.tag = context;
    element.block_margin_left = data->block_margin_left;
    element.block_margin_right = data->block_margin_right;
  } else {
    data->stack_overflow++;
  }
}

ElementState *parse_current_element(parsedata_t *data) {
  if (!data || data->stack_overflow || !data->stacksize)
    return nullptr;
  return &data->elements[data->stacksize - 1];
}

context_t parse_pop(parsedata_t *data) {
  if (data->stack_overflow) {
    if (data->overflow_hidden == data->stack_overflow)
      data->overflow_hidden = 0;
    data->stack_overflow--;
    // End handlers clear the margins of the block they close; those around an
    // element that had none of its own are still in force.
    const ElementState &around = data->elements[data->stacksize - 1];
    data->block_margin_left = around.block_margin_left;
    data->block_margin_right = around.block_margin_right;
    return TAG_NONE;
  }
  if (data->stacksize) {
    data->stacksize--;
    // The caller still wants to know which element was closed.
    ElementState &closed = data->elements[data->stacksize];
    const context_t tag = closed.tag;
    closed = ElementState();
    closed.tag = tag;
    if (data->stacksize > 0) {
      data->block_margin_left = data->elements[data->stacksize - 1].block_margin_left;
      data->block_margin_right =
          data->elements[data->stacksize - 1].block_margin_right;
    } else {
      data->block_margin_left = 0;
      data->block_margin_right = 0;
    }
  }
  return data->elements[data->stacksize].tag;
}

int parse_current_block_margin_left(const parsedata_t *data) {
  return data ? data->block_margin_left : 0;
}

int parse_current_block_margin_right(const parsedata_t *data) {
  return data ? data->block_margin_right : 0;
}

void parse_set_current_block_margins(parsedata_t *data, int left, int right) {
  if (!data || data->stack_overflow)
    return;
  data->block_margin_left = left;
  data->block_margin_right = right;
  if (ElementState *element = parse_current_element(data)) {
    element->block_margin_left = left;
    element->block_margin_right = right;
  }
}

bool parse_in(parsedata_t *data, context_t context) {
  u8 i;
  for (i = 0; i < data->stacksize; i++) {
    if (data->elements[i].tag == context)
      return true;
  }
  return false;
}

u8 parse_resolve_text_transform(const parsedata_t *data) {
  if (!data)
    return 0;
  for (int i = (int)data->stacksize - 1; i >= 0; i--) {
    if (data->elements[i].text_transform != 0)
      return data->elements[i].text_transform;
  }
  return 0;
}
