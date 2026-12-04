/*
    3dslibris - mobi_toc_apply.h

    Apply structured MOBI TOC entries to chapter pages.
*/

#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include <3ds/types.h>

#include "formats/mobi/mobi_structured_toc_parser.h"

class Book;
class IStatusReporter;

namespace mobi_toc_apply {

struct BuildCallbacks {
  std::string (*normalize_heading_needle)(const std::string &text);
  bool (*page_has_heading_needle)(const std::vector<std::string> &lines,
                                  const std::string &needle);
  void (*add_chapter_at_page_if_unique)(Book *book, u16 page,
                                        const std::string &title, u8 level);
};

int HtmlPosToPage(u32 html_pos,
                  const std::vector<std::pair<u32, u32>> &html_to_text_map,
                  const std::vector<u32> &text_cursor_per_page,
                  u32 *text_pos_out = nullptr,
                  bool interpolate_runs = false);

class Session {
public:
  Session();
  ~Session();
  bool
  Begin(Book *book,
        const std::vector<mobi_structured_toc_parser::MobiStructuredTocEntry>
            *entries,
        u32 text_len, bool refine, const std::vector<std::pair<u32, u32>> *map,
        const std::vector<u32> *cursors, const BuildCallbacks &callbacks);
  // Lines captured from pages before their buffers were released; heading
  // checks prefer them and read the live page otherwise.
  void SetPageLines(const std::map<u16, std::vector<std::string> > *lines);
  // Cursors are recorded per layout chunk, so every page a chunk fills shares
  // its start cursor. With this on, a position inside such a run lands on the
  // page its offset into the chunk implies instead of the run's last page.
  void SetRunInterpolation(bool on);
  bool Step();
  size_t Mapped() const;
  size_t Direct() const;
  unsigned Progress() const;

private:
  struct State;
  State *state_;
  Session(const Session &);
  Session &operator=(const Session &);
};

__attribute__((noinline)) size_t BuildChaptersFromStructuredToc(
    Book *book,
    const std::vector<mobi_structured_toc_parser::MobiStructuredTocEntry>
        &entries,
    u32 text_len, size_t *direct_out, bool refine_with_heading_search,
    const std::vector<std::pair<u32, u32>> &html_to_text_map,
    const std::vector<u32> &text_cursor_per_page,
    const BuildCallbacks &callbacks, IStatusReporter *reporter);

} // namespace mobi_toc_apply
