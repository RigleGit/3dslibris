/*
    3dslibris - plain_text_stream.h

    Incremental plain text pagination stream helpers.
*/

#pragma once

#include <string>
#include <vector>

#include <3ds/types.h>

#include "book/book.h"
#include "formats/common/plain_text_perf_utils.h"
#include "parse.h"

namespace plain_text_stream {

// A view into a line of text inside the source text_utf8 buffer.
// The data/size pointers are valid as long as the source string is alive and
// unmodified. No heap allocation — assign-by-value is a cheap struct copy.
struct PlainLineChunk {
  const char *data;
  size_t size;
  bool has_newline;
  bool valid;
};

struct State {
  parsedata_t parsedata;
  size_t cursor;
  PlainLineChunk curr;
  PlainLineChunk next;
  bool prev_blank;
  bool prev_candidate;
  bool detect_heuristic_headings;
  // Heading markers are the book's index (Markdown, not MOBI).
  bool chapters_from_markers;
  // TEXT_BOLD/ITALIC/MONO bytes in the text are style changes (Markdown). In
  // other formats such a byte is whatever the source held.
  bool style_tokens;
  bool initialized;
  bool completed;
  size_t text_bytes_fed;
  // Windowed mode: text_utf8 is a window onto a longer text that the caller
  // refills with AppendWindow. A line that is not complete inside the window
  // (no newline yet) is not consumed unless the window is final.
  bool window_final;
  bool curr_pending, next_pending;
  // Set by ContinueState when it stopped for lack of input (not budget).
  bool wants_data;
  // Optional, set by the caller after init: for every entry ContinueState
  // appends to text_cursor_per_page, the end offset of the same chunk.
  std::vector<u32> *chunk_end_per_page;
  std::string curr_scratch;
  std::string next_scratch;
};

struct ContinueCallbacks {
  bool (*is_blank_line)(const std::string &line);
  bool (*looks_like_plain_chapter_heading)(const std::string &line, bool *is_strong);
  bool (*should_accept_heuristic_heading)(const std::string &line, bool prev_blank,
                                          bool next_blank, bool prev_candidate,
                                          bool next_candidate, bool is_strong);
  void (*add_chapter_if_unique)(Book *book, const std::string &title, u8 level);
  // blank_lines: how many lie between the heading and the text under it.
  bool (*apply_heading_keep_with_next)(parsedata_t *p, int heading_level,
                                       int blank_lines);
  void (*append_inline_image_to_parsedata)(parsedata_t *p, u16 image_id,
                                           InlineImageContext image_context);
  void (*finalize_plain_page)(parsedata_t *p);
  void (*set_non_epub_toc_confidence)(Book *book, bool strong);
  // Only needed with State::style_tokens.
  void (*apply_style)(parsedata_t *p, bool bold, bool italic, bool mono);
};

void InitState(State *state, const parsedata_t &base_parsedata,
               const std::string &text_utf8, bool detect_heuristic_headings);

// Starts a windowed stream over an initially empty window.
void InitStateWindowed(State *state, const parsedata_t &base_parsedata,
                       bool detect_heuristic_headings);

// Drops the consumed prefix of *window, appends n more bytes and keeps the
// state's lines valid. `final` says the text ends with these bytes. Returns
// false (nothing changed) when the window cannot grow.
bool AppendWindow(State *state, std::string *window, const char *more,
                  size_t n, bool final);

bool ContinueState(State *state, const std::string &text_utf8, u32 budget_ms,
                   u16 page_budget, u16 min_pages_before_stop,
                   std::vector<u32> *text_cursor_per_page,
                   plain_text_perf_utils::PlainTextStreamPerf *perf_out,
                   const ContinueCallbacks &callbacks);

} // namespace plain_text_stream
