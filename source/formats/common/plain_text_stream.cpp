/*
    3dslibris - plain_text_stream.cpp

    Incremental plain text pagination stream helpers.
*/

#include "formats/common/plain_text_stream.h"

#include "book/book_xml.h"
#include "formats/common/cache_memory_utils.h"
#include "formats/mobi/mobi_heading_markers.h"
#include "formats/mobi/mobi_image_token.h"
#include "formats/mobi/mobi_link_token.h"
#include "shared/text_token_constants.h"

namespace plain_text_stream {

using plain_text_perf_utils::CapturePlainTextPerfBaseline;
using plain_text_perf_utils::FillPlainTextStreamPerf;
using plain_text_perf_utils::PlainTextPerfBaseline;
using plain_text_perf_utils::PlainTextStreamPerf;

// A MOBI link boundary in the text: id 0 closes the open link, any other id
// opens one. The parse stack remembers it so a page break reopens the link.
static void ApplyMobiLinkToken(parsedata_t *p, u16 id) {
  if (!p || p->stacksize == 0)
    return;
  const u8 top = (u8)(p->stacksize - 1);
  if (id == 0) {
    if (p->elements[top].link_active && p->elements[top].link_href_id != 0 &&
        parse_append_page_byte(p, TEXT_LINK_END)) {
      p->elements[top].link_active = false;
      p->elements[top].link_href_id = 0;
    }
    return;
  }
  if (p->elements[top].link_active || p->buflen + 2 > PAGEBUFSIZE)
    return;
  parse_append_page_byte(p, TEXT_LINK_START);
  parse_append_page_byte(p, (u32)id);
  p->elements[top].link_active = true;
  p->elements[top].link_href_id = id;
}

static bool IsStyleToken(unsigned char c) {
  return (c >= TEXT_BOLD_ON && c <= TEXT_ITALIC_OFF) || c == TEXT_MONO_ON ||
         c == TEXT_MONO_OFF;
}

// The parser's style state must follow the token: text is measured with it and
// a new page restores it.
static void ApplyStyleToken(parsedata_t *p, unsigned char c,
                            const ContinueCallbacks &callbacks) {
  if (!callbacks.apply_style)
    return;
  bool bold = p->bold, italic = p->italic, mono = p->mono;
  if (c == TEXT_BOLD_ON || c == TEXT_BOLD_OFF)
    bold = c == TEXT_BOLD_ON;
  else if (c == TEXT_ITALIC_ON || c == TEXT_ITALIC_OFF)
    italic = c == TEXT_ITALIC_ON;
  else
    mono = c == TEXT_MONO_ON;
  callbacks.apply_style(p, bold, italic, mono);
}

// With !final, a line without its newline is incomplete: *pending is set and
// the cursor stays put.
static PlainLineChunk ReadNextLineChunk(const std::string &text, size_t *cursor,
                                        bool final, bool *pending) {
  PlainLineChunk out = {nullptr, 0, false, false};
  *pending = false;
  if (!cursor || *cursor > text.size())
    return out;

  const size_t start = *cursor;
  const size_t end = text.find('\n', start);
  if (end == std::string::npos && !final) {
    *pending = true;
    out.data = nullptr;
    return out;
  }
  out.data = text.data() + start;
  if (end == std::string::npos) {
    out.size = text.size() - start;
    out.has_newline = false;
    *cursor = text.size() + 1;
  } else {
    out.size = end - start;
    out.has_newline = true;
    *cursor = end + 1;
  }
  out.valid = true;
  return out;
}

static bool HasHeadingMarker(const PlainLineChunk &line) {
  for (size_t i = 0; i < line.size; ++i)
    if (mobi_heading_markers::HeadingLevelFromMarker(
            (unsigned char)line.data[i]) > 0)
      return true;
  return false;
}

// Only spaces and style tokens: nothing to read on the line.
static bool IsEmptyLine(const char *data, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    const unsigned char c = (unsigned char)data[i];
    if (c > ' ' || c == TEXT_IMAGE ||
        mobi_heading_markers::HeadingLevelFromMarker(c) > 0)
      return false;
  }
  return true;
}

// Empty lines between the current line and the next one with something on it;
// 0 past kMaxBlankLines. False when the window ends before that can be told.
static bool CountBlankLinesAhead(const State &state, const std::string &text,
                                 int *count) {
  static const int kMaxBlankLines = 8;
  *count = 0;
  if (!state.next.valid || !IsEmptyLine(state.next.data, state.next.size))
    return true;
  size_t pos = state.cursor;
  for (int n = 1; n <= kMaxBlankLines; ++n) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) {
      if (!state.window_final)
        return false;
      end = text.size();
    }
    if (pos >= text.size() || !IsEmptyLine(text.data() + pos, end - pos)) {
      *count = n;
      return true;
    }
    pos = end + 1;
  }
  return true;
}

void InitState(State *state, const parsedata_t &base_parsedata,
               const std::string &text_utf8, bool detect_heuristic_headings) {
  if (!state)
    return;
  state->parsedata = base_parsedata;
  state->cursor = 0;
  state->prev_blank = true;
  state->prev_candidate = false;
  state->detect_heuristic_headings = detect_heuristic_headings;
  state->chapters_from_markers = false;
  state->style_tokens = false;
  state->initialized = false;
  state->completed = false;
  state->text_bytes_fed = 0;
  state->window_final = true;
  state->curr_pending = state->next_pending = false;
  state->wants_data = false;
  state->chunk_end_per_page = nullptr;
  state->curr_scratch.clear();
  state->next_scratch.clear();
  state->curr = {nullptr, 0, false, false};
  state->next = {nullptr, 0, false, false};
  parse_push(&state->parsedata, TAG_PRE);

  bool pending = false;
  state->curr = ReadNextLineChunk(text_utf8, &state->cursor, true, &pending);
  state->next = ReadNextLineChunk(text_utf8, &state->cursor, true, &pending);
  state->initialized = true;
}

void InitStateWindowed(State *state, const parsedata_t &base_parsedata,
                       bool detect_heuristic_headings) {
  if (!state)
    return;
  const std::string empty;
  InitState(state, base_parsedata, empty, detect_heuristic_headings);
  state->cursor = 0;
  state->curr = {nullptr, 0, false, false};
  state->next = {nullptr, 0, false, false};
  state->window_final = false;
  state->curr_pending = true;
  state->next_pending = false;
}

bool AppendWindow(State *state, std::string *window, const char *more,
                  size_t n, bool final) {
  if (!state || !window)
    return false;
  const char *const base = window->data();
  size_t drop = state->cursor < window->size() ? state->cursor : window->size();
  size_t curr_off = 0, next_off = 0;
  if (state->curr.valid) {
    curr_off = (size_t)(state->curr.data - base);
    drop = curr_off;
  } else if (state->next.valid)
    drop = (size_t)(state->next.data - base);
  if (state->next.valid)
    next_off = (size_t)(state->next.data - base);
  // Growing must be possible before anything is dropped or moved.
  if (!cache_memory::CanAppend(*window, n))
    return false;
  window->erase(0, drop);
  window->append(more, n);
  state->cursor = state->cursor > drop ? state->cursor - drop : 0;
  if (state->curr.valid)
    state->curr.data = window->data() + (curr_off - drop);
  if (state->next.valid)
    state->next.data = window->data() + (next_off - drop);
  state->window_final = final;
  return true;
}

bool ContinueState(State *state, const std::string &text_utf8, u32 budget_ms,
                   u16 page_budget, u16 min_pages_before_stop,
                   std::vector<u32> *text_cursor_per_page,
                   PlainTextStreamPerf *perf_out,
                   const ContinueCallbacks &callbacks) {
  if (!state || !state->initialized || state->completed)
    return true;
  if (!callbacks.is_blank_line || !callbacks.looks_like_plain_chapter_heading ||
      !callbacks.should_accept_heuristic_heading ||
      !callbacks.add_chapter_if_unique || !callbacks.apply_heading_keep_with_next ||
      !callbacks.append_inline_image_to_parsedata || !callbacks.finalize_plain_page ||
      !callbacks.set_non_epub_toc_confidence) {
    return true;
  }

  const u64 t_begin = osGetTime();
  const u16 page_start = state->parsedata.book->GetPageCount();
  u16 last_page_count = state->parsedata.book->GetPageCount();
  const size_t bytes_before_stream = state->text_bytes_fed;
  PlainTextPerfBaseline perf_baseline;
  CapturePlainTextPerfBaseline(state->parsedata, &perf_baseline);

  state->wants_data = false;
  for (;;) {
    if (state->curr_pending) {
      state->curr = ReadNextLineChunk(text_utf8, &state->cursor,
                                      state->window_final, &state->curr_pending);
      if (state->curr_pending) {
        state->wants_data = true;
        break;
      }
      state->next = ReadNextLineChunk(text_utf8, &state->cursor,
                                      state->window_final, &state->next_pending);
    } else if (state->next_pending) {
      state->next = ReadNextLineChunk(text_utf8, &state->cursor,
                                      state->window_final, &state->next_pending);
    }
    // The next line is the lookahead of the heading heuristics.
    if (state->next_pending) {
      state->wants_data = true;
      break;
    }
    if (!state->curr.valid)
      break;
    // Looked up before anything of a heading line is laid out.
    int blank_lines = 0;
    if (HasHeadingMarker(state->curr) &&
        !CountBlankLinesAhead(*state, text_utf8, &blank_lines)) {
      state->wants_data = true;
      break;
    }
    bool curr_blank = false;
    bool next_blank = false;
    bool curr_candidate = false;
    const bool heuristic_headings = state->detect_heuristic_headings;
    bool curr_keep_with_next = false;
    if (heuristic_headings) {
      // Construct temporary strings only for the heuristic heading path (TXT
      // format). For MOBI, detect_heuristic_headings is false so this is skipped.
      std::string &curr_str = state->curr_scratch;
      curr_str.assign(state->curr.data, state->curr.size);
      std::string &next_str = state->next_scratch;
      if (state->next.valid)
        next_str.assign(state->next.data, state->next.size);
      else
        next_str.clear();
      curr_blank = callbacks.is_blank_line(curr_str);
      next_blank = !state->next.valid || callbacks.is_blank_line(next_str);

      bool curr_strong = false;
      curr_candidate =
          callbacks.looks_like_plain_chapter_heading(curr_str, &curr_strong);
      bool next_strong = false;
      bool next_candidate =
          state->next.valid &&
          callbacks.looks_like_plain_chapter_heading(next_str, &next_strong);
      curr_keep_with_next = callbacks.should_accept_heuristic_heading(
          curr_str, state->prev_blank, next_blank, state->prev_candidate,
          next_candidate, curr_strong);

      if (curr_keep_with_next)
        callbacks.add_chapter_if_unique(state->parsedata.book, curr_str, 0);
    }

    const size_t bytes_before = state->text_bytes_fed;
    if (state->curr.size > 0) {
      size_t segment_start = 0;
      size_t pos = 0;
      while (pos < state->curr.size) {
        unsigned char c = (unsigned char)state->curr.data[pos];
        const InlineImageContext image_context =
            (c == TEXT_IMAGE_CONTEXT_DEFAULT)
                ? INLINE_IMAGE_CONTEXT_DEFAULT
                : (c == TEXT_IMAGE_LEADING_PARAGRAPH)
                      ? INLINE_IMAGE_CONTEXT_LEADING_PARAGRAPH
                      : (c == TEXT_IMAGE_FIGURE_WITH_CAPTION)
                            ? INLINE_IMAGE_CONTEXT_FIGURE_WITH_CAPTION
                            : INLINE_IMAGE_CONTEXT_DEFAULT;
        const bool context_marker =
            c == TEXT_IMAGE_CONTEXT_DEFAULT ||
            (c == TEXT_IMAGE_LEADING_PARAGRAPH) ||
            c == TEXT_IMAGE_FIGURE_WITH_CAPTION;
        const int heading_level = mobi_heading_markers::HeadingLevelFromMarker(c);
        const bool image_marker =
            (c == TEXT_IMAGE) ||
            (context_marker && pos + 1 < state->curr.size &&
             (unsigned char)state->curr.data[pos + 1] == TEXT_IMAGE);
        if (heading_level > 0) {
          if (pos > segment_start) {
            const size_t len = pos - segment_start;
            xml::book::chardata(&state->parsedata,
                                state->curr.data + segment_start, (int)len);
            state->text_bytes_fed += len;
          }
          callbacks.apply_heading_keep_with_next(&state->parsedata, heading_level,
                                                 blank_lines);
          state->text_bytes_fed += 1;
          pos++;
          segment_start = pos;
          if (state->chapters_from_markers) {
            // The title is the rest of the line without its style tokens. Added
            // after keep-with-next: the heading may just have changed page.
            std::string title;
            for (size_t i = pos; i < state->curr.size; ++i)
              if ((unsigned char)state->curr.data[i] >= ' ')
                title += state->curr.data[i];
            callbacks.add_chapter_if_unique(state->parsedata.book, title,
                                            (u8)(heading_level - 1));
          }
          continue;
        }
        if (state->style_tokens && IsStyleToken(c)) {
          if (pos > segment_start) {
            const size_t len = pos - segment_start;
            xml::book::chardata(&state->parsedata,
                                state->curr.data + segment_start, (int)len);
            state->text_bytes_fed += len;
          }
          ApplyStyleToken(&state->parsedata, c, callbacks);
          state->text_bytes_fed += 1;
          segment_start = ++pos;
          continue;
        }
        if (c == TEXT_IMAGE && pos + 2 < state->curr.size &&
            mobi_link_token::IsLinkHi((unsigned char)state->curr.data[pos + 1])) {
          // A MOBI link boundary: id 0 closes the open link.
          if (pos > segment_start) {
            const size_t len = pos - segment_start;
            xml::book::chardata(&state->parsedata,
                                state->curr.data + segment_start, (int)len);
            state->text_bytes_fed += len;
          }
          const unsigned link_id = mobi_link_token::Decode(
              (unsigned char)state->curr.data[pos + 1],
              (unsigned char)state->curr.data[pos + 2]);
          ApplyMobiLinkToken(&state->parsedata, (u16)link_id);
          state->text_bytes_fed += 3;
          pos += 3;
          segment_start = pos;
          continue;
        }
        if (!image_marker) {
          pos++;
          continue;
        }

        if (pos > segment_start) {
          const size_t len = pos - segment_start;
          xml::book::chardata(&state->parsedata,
                              state->curr.data + segment_start, (int)len);
          state->text_bytes_fed += len;
        }

        size_t image_pos = pos + (context_marker ? 1 : 0);
        if (image_pos + 2 >= state->curr.size) {
          state->text_bytes_fed += state->curr.size - pos;
          segment_start = state->curr.size;
          break;
        }

        const u16 image_id = mobi_image_token::Decode(
            (unsigned char)state->curr.data[image_pos + 1],
            (unsigned char)state->curr.data[image_pos + 2]);
        callbacks.append_inline_image_to_parsedata(&state->parsedata, image_id,
                                                   image_context);
        size_t consumed = context_marker ? 4 : 3;
        state->text_bytes_fed += consumed;
        pos += consumed;
        segment_start = pos;
      }

      if (segment_start < state->curr.size) {
        const size_t len = state->curr.size - segment_start;
        xml::book::chardata(&state->parsedata,
                            state->curr.data + segment_start, (int)len);
        state->text_bytes_fed += len;
      }
    }
    if (state->curr.has_newline) {
      xml::book::chardata(&state->parsedata, "\n", 1);
      state->text_bytes_fed += 1;
    }

    if (text_cursor_per_page) {
      const u16 new_page_count = state->parsedata.book->GetPageCount();
      while (last_page_count < new_page_count) {
        text_cursor_per_page->push_back((u32)bytes_before);
        if (state->chunk_end_per_page)
          state->chunk_end_per_page->push_back((u32)state->text_bytes_fed);
        last_page_count++;
      }
    }

    state->prev_blank = heuristic_headings ? curr_blank : false;
    state->prev_candidate = heuristic_headings ? curr_candidate : false;
    state->curr = state->next;
    state->next = ReadNextLineChunk(text_utf8, &state->cursor,
                                    state->window_final, &state->next_pending);

    const u16 pages_done = state->parsedata.book->GetPageCount() - page_start;
    const bool have_min_pages =
        state->parsedata.book->GetPageCount() >= min_pages_before_stop;
    if (page_budget > 0 && pages_done >= page_budget && have_min_pages)
      break;
    if (budget_ms > 0 && (osGetTime() - t_begin) >= budget_ms && have_min_pages)
      break;
  }

  if (!state->wants_data && !state->curr.valid) {
    parse_pop(&state->parsedata);
    callbacks.finalize_plain_page(&state->parsedata);
    if (state->detect_heuristic_headings)
      callbacks.set_non_epub_toc_confidence(state->parsedata.book, false);
    else if (state->chapters_from_markers)
      callbacks.set_non_epub_toc_confidence(state->parsedata.book, true);
    else
      state->parsedata.book->ClearTocConfidence();
    state->completed = true;
  }

  if (perf_out) {
    const u64 stream_ms = osGetTime() - t_begin;
    const u32 input_bytes = (u32)(state->text_bytes_fed - bytes_before_stream);
    const u16 pages_generated = state->parsedata.book->GetPageCount() - page_start;
    FillPlainTextStreamPerf(state->parsedata, perf_baseline, stream_ms,
                            input_bytes, pages_generated, perf_out);
  }

  return state->completed;
}

} // namespace plain_text_stream
