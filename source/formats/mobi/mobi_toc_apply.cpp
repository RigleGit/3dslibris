/*
    3dslibris - mobi_toc_apply.cpp

    Apply structured MOBI TOC entries to chapter pages.
*/

#include "formats/mobi/mobi_toc_apply.h"

#include <algorithm>
#include <ctype.h>
#include <set>
#include <new>
#include <stdio.h>

#include "book/book.h"
#include "shared/debug_log.h"
#include "formats/common/page_text_extract_utils.h"
#include "formats/mobi/mobi_position_map.h"
#include "shared/status_reporter.h"

namespace {

static const u32 kMobiNullIndex = mobi_structured_toc_parser::kMobiNullIndex;
typedef mobi_structured_toc_parser::MobiStructuredTocEntry
    MobiStructuredTocEntry;

std::string TrimAsciiWhitespaceLocal(const std::string &in) {
  size_t start = 0;
  while (start < in.size() && isspace((unsigned char)in[start]))
    start++;
  size_t end = in.size();
  while (end > start && isspace((unsigned char)in[end - 1]))
    end--;
  return in.substr(start, end - start);
}

std::string CollapseAsciiWhitespaceLocal(const std::string &in) {
  std::string out;
  out.reserve(in.size());
  bool last_space = false;
  for (size_t i = 0; i < in.size(); i++) {
    unsigned char c = (unsigned char)in[i];
    if (isspace(c)) {
      if (!last_space && !out.empty()) {
        out.push_back(' ');
        last_space = true;
      }
      continue;
    }
    out.push_back((char)c);
    last_space = false;
  }
  return out;
}

} // namespace

namespace mobi_toc_apply {

int HtmlPosToPage(u32 html_pos,
                  const std::vector<std::pair<u32, u32>> &html_to_text_map,
                  const std::vector<u32> &text_cursor_per_page,
                  u32 *text_pos_out, bool interpolate_runs) {
  if (text_pos_out)
    *text_pos_out = 0;
  if (html_to_text_map.size() < 2 || text_cursor_per_page.empty())
    return -1;

  size_t lo = 0, hi = html_to_text_map.size() - 1;
  while (lo + 1 < hi) {
    size_t mid = (lo + hi) / 2;
    if (html_to_text_map[mid].first <= html_pos)
      lo = mid;
    else
      hi = mid;
  }
  const u32 h0 = html_to_text_map[lo].first;
  const u32 t0 = html_to_text_map[lo].second;
  const u32 h1 = html_to_text_map[hi].first;
  const u32 t1 = html_to_text_map[hi].second;
  u32 text_pos;
  if (h1 == h0)
    text_pos = t0;
  else {
    double frac = (double)(html_pos - h0) / (double)(h1 - h0);
    if (frac < 0.0)
      frac = 0.0;
    if (frac > 1.0)
      frac = 1.0;
    text_pos = t0 + (u32)(frac * (double)(t1 - t0));
  }

  if (text_pos_out)
    *text_pos_out = text_pos;

  lo = 0;
  hi = text_cursor_per_page.size();
  while (lo + 1 < hi) {
    size_t mid = (lo + hi) / 2;
    if (text_cursor_per_page[mid] <= text_pos)
      lo = mid;
    else
      hi = mid;
  }
  if (interpolate_runs && lo > 0 &&
      text_cursor_per_page[lo - 1] == text_cursor_per_page[lo]) {
    // Pages lo-run..lo all start inside one chunk that begins at `start`;
    // text_pos is somewhere in that chunk, not necessarily on its last page.
    const u32 start = text_cursor_per_page[lo];
    size_t first = lo;
    while (first > 0 && text_cursor_per_page[first - 1] == start)
      --first;
    const size_t pages = lo - first + 1;
    const u32 end = lo + 1 < text_cursor_per_page.size()
                        ? text_cursor_per_page[lo + 1]
                        : html_to_text_map.back().second;
    size_t pick = first;
    if (end > start && text_pos > start) {
      const double frac = (double)(text_pos - start) / (double)(end - start);
      pick = first + (size_t)(frac * (double)pages);
      if (pick > lo)
        pick = lo;
    }
    lo = pick;
  }
  return (int)lo;
}

int HtmlPosToLinkPage(u32 html_pos,
                      const std::vector<std::pair<u32, u32>> &html_to_text_map,
                      const std::vector<u32> &text_cursor_per_page,
                      const std::vector<u32> &chunk_end_per_page) {
  u32 text_pos = 0;
  if (HtmlPosToPage(html_pos, html_to_text_map, text_cursor_per_page,
                    &text_pos) < 0)
    return -1;
  const std::vector<u32> &c = text_cursor_per_page;
  if (c.empty() || chunk_end_per_page.size() != c.size())
    return -1;
  if (text_pos < c[0])
    return 0;
  size_t lo = (size_t)(std::upper_bound(c.begin(), c.end(), text_pos) - c.begin()) - 1;
  const u32 start = c[lo], end = chunk_end_per_page[lo];
  if (text_pos >= end)
    return (int)lo + 1; // past the chunk: on the page filling after it
  size_t first = lo;
  while (first > 0 && c[first - 1] == start)
    --first;
  // The chunk covers the pages of its run and the one filling after it.
  const size_t pages = lo - first + 2;
  const double frac = (double)(text_pos - start) / (double)(end - start);
  size_t pick = first + (size_t)(frac * (double)pages);
  if (pick > lo + 1)
    pick = lo + 1;
  return (int)pick;
}

struct Session::State {
  Book *book;
  const std::vector<MobiStructuredTocEntry> *entries;
  const std::vector<std::pair<u32, u32>> *map;
  const std::vector<u32> *cursors;
  BuildCallbacks callbacks;
  u32 text_len;
  unsigned count, entry = 0, scan_start = 0, probe = 0;
  size_t mapped = 0, direct = 0;
  bool precise, search, has_pos = false, interpolate_runs = false;
  enum Phase { Entry, Near, Scan, Commit, Done } phase = Entry;
  int best = -1;
  // `label` is "chapter 9" of "Chapter 9: Title": a page may end with it, or
  // word the rest differently from the index.
  std::string clean, needle, label;
  std::set<std::string> titles;
  std::set<u16> used;
  const std::map<u16, std::vector<std::string> > *page_lines = NULL;
  std::string Normalize(const std::string &text) const {
    return callbacks.normalize_heading_needle
               ? callbacks.normalize_heading_needle(text)
               : text;
  }
  // A list of contents names every chapter, and is not where any of them is.
  bool IsContentsList(const std::vector<std::string> &lines) const {
    size_t text = 0, listed = 0;
    for (const std::string &line : lines) {
      const std::string norm = Normalize(line);
      if (norm.empty())
        continue;
      ++text;
      listed += titles.count(norm);
    }
    return listed >= 4 && listed * 2 >= text;
  }
  bool Matches(unsigned page, bool by_label) {
    if (!callbacks.page_has_heading_needle)
      return false;
    std::vector<std::string> extracted;
    const std::vector<std::string> *lines = NULL;
    if (page_lines) {
      const std::map<u16, std::vector<std::string> >::const_iterator it =
          page_lines->find((u16)page);
      if (it != page_lines->end())
        lines = &it->second;
    }
    if (!lines) {
      extracted = page_text_extract_utils::ExtractTextLinesFromPage(
          book->GetPage(page));
      lines = &extracted;
    }
    bool found = false;
    if (by_label) {
      for (size_t i = 0; !found && i < lines->size(); ++i)
        found = Normalize((*lines)[i]) == label;
    } else {
      found = callbacks.page_has_heading_needle(*lines, needle);
    }
    return found && !IsContentsList(*lines);
  }
};
Session::Session() : state_(NULL) {}
Session::~Session() {
  delete state_;
}
bool Session::Begin(Book *book,
                    const std::vector<MobiStructuredTocEntry> *entries,
                    u32 text_len, bool refine,
                    const std::vector<std::pair<u32, u32>> *map,
                    const std::vector<u32> *cursors,
                    const BuildCallbacks &callbacks) {
  delete state_;
  state_ = new (std::nothrow) State;
  if (!state_ || !book || !entries || !map || !cursors)
    return false;
  State &s = *state_;
  s.book = book;
  s.entries = entries;
  s.text_len = text_len;
  s.map = map;
  s.cursors = cursors;
  s.callbacks = callbacks;
  s.count = book->GetPageCount();
  s.precise = mobi_position_map::LooksUsableForToc(*map, *cursors);
  s.search = refine || s.precise;
  for (const auto &e : *entries)
    if (e.pos == kMobiNullIndex)
      s.search = true;
  for (const auto &e : *entries)
    s.titles.insert(s.Normalize(CollapseAsciiWhitespaceLocal(
        TrimAsciiWhitespaceLocal(e.title))));
  s.titles.erase(std::string());
  if (entries->empty() || !s.count)
    s.phase = State::Done;
  return true;
}
void Session::SetPageLines(
    const std::map<u16, std::vector<std::string> > *lines) {
  if (state_)
    state_->page_lines = lines;
}
void Session::SetRunInterpolation(bool on) {
  if (state_)
    state_->interpolate_runs = on;
}
size_t Session::Mapped() const {
  return state_ ? state_->mapped : 0;
}
size_t Session::Direct() const {
  return state_ ? state_->direct : 0;
}
unsigned Session::Progress() const {
  return state_ ? state_->entry : 0;
}
bool Session::Step() {
  if (!state_ || state_->phase == State::Done)
    return true;
  State &s = *state_;
  if (s.phase == State::Entry) {
    if (s.entry == s.entries->size()) {
      s.phase = State::Done;
      return true;
    }
    const auto &e = (*s.entries)[s.entry];
    s.clean = CollapseAsciiWhitespaceLocal(TrimAsciiWhitespaceLocal(e.title));
    if (s.clean.empty()) {
      ++s.entry;
      return false;
    }
    s.needle = s.Normalize(s.clean);
    const size_t colon = s.clean.find(':');
    s.label = colon == std::string::npos ? std::string()
                                         : s.Normalize(s.clean.substr(0, colon));
    s.has_pos = e.pos != kMobiNullIndex;
    s.best = -1;
    s.probe = 0;
    if (s.has_pos) {
      if (s.precise)
        s.best = HtmlPosToPage(e.pos, *s.map, *s.cursors, NULL,
                               s.interpolate_runs);
      if (s.best < 0 || s.best >= (int)s.count) {
        double ratio = (double)e.pos / (double)(s.text_len ? s.text_len : 1);
        if (ratio > 1)
          ratio = 1;
        s.best = (u16)(ratio * (double)(s.count - 1));
      }
      s.phase = s.search && s.callbacks.page_has_heading_needle ? State::Near
                                                                : State::Commit;
    } else
      s.phase = s.search && s.callbacks.page_has_heading_needle ? State::Scan
                                                                : State::Commit;
  } else if (s.phase == State::Near) {
    // guess, guess-1, guess+1, ... radius four: first for the whole title,
    // then again for a line that is only its label.
    const bool by_label = s.probe >= 9;
    const unsigned step = s.probe % 9;
    const int delta = (step + 1) / 2;
    const int page = s.best + (step % 2 ? -delta : delta);
    ++s.probe;
    if (page >= 0 && page < (int)s.count &&
        (by_label ? s.label : s.needle).size() >= 3 &&
        s.Matches(page, by_label)) {
      s.best = page;
      s.phase = State::Commit;
    } else if (s.probe == (s.label.empty() ? 9u : 18u))
      s.phase = State::Commit;
  } else if (s.phase == State::Scan) {
    if (s.probe == s.count)
      s.phase = State::Commit;
    else {
      const unsigned p = (s.scan_start + s.probe++) % s.count;
      if (s.Matches(p, false)) {
        s.best = p;
        s.phase = State::Commit;
      }
    }
  } else if (s.phase == State::Commit) {
    if (s.best >= 0 && s.best < (int)s.count && s.used.insert(s.best).second) {
      const auto &e = (*s.entries)[s.entry];
      if (s.callbacks.add_chapter_at_page_if_unique)
        s.callbacks.add_chapter_at_page_if_unique(s.book, s.best, s.clean,
                                                  e.level);
      else
        s.book->AddChapter(s.best, s.clean, e.level);
      ++s.mapped;
      if (s.has_pos)
        ++s.direct;
      s.scan_start = s.best;
    }
    ++s.entry;
    s.phase = State::Entry;
  }
  return false;
}
size_t BuildChaptersFromStructuredToc(
    Book *book, const std::vector<MobiStructuredTocEntry> &entries,
    u32 text_len, size_t *direct_out, bool refine,
    const std::vector<std::pair<u32, u32>> &map,
    const std::vector<u32> &cursors, const BuildCallbacks &callbacks,
    IStatusReporter *reporter) {
  Session session;
  if (!session.Begin(book, &entries, text_len, refine, &map, &cursors,
                     callbacks)) {
    if (direct_out)
      *direct_out = 0;
    return 0;
  }
  session.SetRunInterpolation(true);
  while (!session.Step()) {
  }
  if (direct_out)
    *direct_out = session.Direct();
  DBG_LOGF(reporter, "MOBI TOC mapped=%u direct=%u", (unsigned)session.Mapped(),
           (unsigned)session.Direct());
  return session.Mapped();
}

} // namespace mobi_toc_apply
