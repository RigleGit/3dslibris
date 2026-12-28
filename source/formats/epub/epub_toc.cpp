/*

dslibris - an ebook reader for the Nintendo DS.

 Copyright (C) 2007-2008 Ray Haleblian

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

#include "formats/epub/epub_toc.h"

#include "book/book_parse_deps.h"
#include "shared/debug_log.h"
#include "formats/epub/epub_limits.h"
#include "formats/epub/epub_manifest.h"
#include "formats/epub/epub_ncx_parser.h"
#include "formats/epub/epub_package_toc_utils.h"
#include "formats/epub/epub_toc_diag_utils.h"
#include "formats/epub/epub_toc_package_loader_utils.h"
#include "formats/epub/epub_toc_title_match_utils.h"
#include "formats/epub/epub_zip_utils.h"
#include "minizip/unzip.h"
#include "shared/path_utils.h"
#include "shared/string_utils.h"
#include <3ds.h>
#include <algorithm>
#include <map>
#include <stdio.h>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

typedef BookParseDeps EpubDeps;

static EpubDeps BuildEpubDeps(Book *book) { return BuildBookParseDeps(book); }
using epub_toc_diag_utils::ClipForDiag;
using epub_toc_diag_utils::LogResolvedChapterSamples;
using epub_toc_diag_utils::LogTocEntrySamples;
using epub_toc_diag_utils::LogTocResolveDecision;
using epub_toc_diag_utils::NormalizeAsciiSearchText;
using epub_toc_diag_utils::NormalizeTocTitle;
using epub_package_toc_utils::BuildDocPath;
using epub_package_toc_utils::ExtractHrefFragment;
using epub_package_toc_utils::FindManifestItemPath;
using epub_package_toc_utils::LocateZipEntrySafe;
using epub_package_toc_utils::LookupTocProxyHref;
using epub_package_toc_utils::NormalizeFragmentId;
using epub_package_toc_utils::ReadZipEntryText;
using epub_toc_package_loader_utils::BuildPageStartMapFromPackage;
using epub_toc_package_loader_utils::LoadTocEntriesFromPackage;
using epub_toc_title_match_utils::FindChapterPageFromParsedHeadings;
using epub_toc_title_match_utils::FindTocTitlePageGlobal;
using epub_toc_title_match_utils::FindTocTitlePageInDocRange;
using epub_toc_title_match_utils::PathLooksLikeTocDocForFallback;

// A proxy target keeps the same priority as the inline resolver: a live
// anchor, an exact document key, then that document without fragment/query.
static bool ResolveTocProxyTarget(
    Book *book, const std::string &proxy_href,
    const std::map<std::string, u16> &page_start_by_href, u16 *page_out) {
  if (book->FindChapterAnchorPage(proxy_href, page_out))
    return true;

  std::string proxy_key = NormalizePath(proxy_href);
  if (!proxy_key.empty()) {
    auto hit_exact = page_start_by_href.find(proxy_key);
    if (hit_exact != page_start_by_href.end()) {
      *page_out = hit_exact->second;
      return true;
    }
  }

  std::string proxy_nofrag = NormalizePath(StripFragmentAndQuery(proxy_href));
  if (proxy_nofrag.empty())
    return false;
  auto hit_nofrag = page_start_by_href.find(proxy_nofrag);
  if (hit_nofrag == page_start_by_href.end())
    return false;
  *page_out = hit_nofrag->second;
  return true;
}

namespace {

// Where each document of the book starts, by the names a link may use for it.
struct DocumentStarts {
  explicit DocumentStarts(const std::map<std::string, u16> &starts)
      : by_href(starts) {
    std::unordered_set<std::string> shared_paths, shared_names;
    // A name that two documents answer to identifies neither.
    auto add = [](std::unordered_map<std::string, u16> *map,
                  std::unordered_set<std::string> *shared,
                  const std::string &name, u16 page) {
      if (name.empty() || shared->count(name) ||
          map->insert(std::make_pair(name, page)).second)
        return;
      map->erase(name);
      shared->insert(name);
    };
    for (const auto &start : by_href) {
      const std::string lower = ToLowerAscii(start.first);
      pages.push_back(start.second);
      add(&by_lower_href, &shared_paths, lower, start.second);
      add(&by_file_name, &shared_names, BasenamePath(lower), start.second);
    }
    std::sort(pages.begin(), pages.end());
    pages.erase(std::unique(pages.begin(), pages.end()), pages.end());
  }

  const std::map<std::string, u16> &by_href;
  std::unordered_map<std::string, u16> by_lower_href;
  std::unordered_map<std::string, u16> by_file_name;
  std::vector<u16> pages;
};

template <typename Pages>
bool FindPage(const Pages &pages, const std::string &name, u16 *page) {
  const auto hit = pages.find(name);
  if (hit == pages.end())
    return false;
  *page = hit->second;
  return true;
}

// The start of the linked document, for the preparation: by its path as
// written, then ignoring case, and last by a file name only one document has.
bool FindLinkedDocumentStart(const DocumentStarts &starts,
                                    const std::string &href, u16 *page) {
  const std::string document = NormalizePath(StripFragmentAndQuery(href));
  const std::string lower = ToLowerAscii(document);
  return FindPage(starts.by_href, document, page) ||
         FindPage(starts.by_lower_href, lower, page) ||
         FindPage(starts.by_file_name, BasenamePath(lower), page);
}

} // namespace

// A document with nothing visible starts at the page that follows it. When it
// closes the book that page does not exist, so its entries go to the last one.
static void ClampChaptersToLastPage(Book *book) {
  const u16 pages = book->GetPageCount();
  bool past_end = false;
  for (const auto &chapter : book->GetChapters())
    past_end |= chapter.page >= pages;
  if (!past_end || pages == 0)
    return;
  const std::vector<ChapterEntry> chapters = book->GetChapters();
  book->ClearChapters();
  for (const auto &chapter : chapters)
    book->AddChapter(chapter.page < pages ? chapter.page : (u16)(pages - 1),
                     chapter.title, chapter.level);
}

void ResolveEpubTocFromPackageData(
    unzFile uf, Book *book, epub_data_t &parsedata, const std::string &folder,
    const std::map<std::string, u16> &page_start_by_href,
    IStatusReporter *reporter, epub_relayout_memo::TocMemo *toc_memo) {
  if (!epub_limits::kEnableRealTocResolve) {
    if (reporter)
      DBG_LOG(reporter, "EPUB: TOC resolve skipped (safe mode)");
    ClampChaptersToLastPage(book);
    return;
  }

  std::vector<toc_entry_t> toc_entries;
  if (reporter)
    DBG_LOG(reporter, "EPUB: TOC resolve begin");

  // The entries are a function of the archive alone, so a relayout of the same
  // file reuses them; page mapping below still runs on the new layout.
  if (toc_memo && toc_memo->loaded) {
    toc_entries = toc_memo->entries;
  } else {
    LoadTocEntriesFromPackage(uf, parsedata, folder, &toc_entries, reporter);
    if (toc_memo) {
      toc_memo->entries = toc_entries;
      toc_memo->loaded = true;
    }
  }
  if (reporter && !toc_entries.empty())
    LogTocEntrySamples(reporter, "TOC package load", toc_entries, 5);
  if (!toc_entries.empty()) {
    std::vector<ChapterEntry> resolved;
    // A part and its first chapter often start on the same page: both stay.
    std::set<std::pair<u16, std::string>> listed;
    size_t empty_title_count = 0;
    const DocumentStarts starts(page_start_by_href);
    for (size_t i = 0; i < toc_entries.size(); i++) {
      std::string key = NormalizePath(toc_entries[i].href);
      if (key.empty())
        continue;

      u16 page = 0;
      bool resolved_page = false;

      // For fragment hrefs, try the anchor map first so each section of a
      // multi-chapter document maps to its own page instead of the doc start.
      const bool has_fragment =
          toc_entries[i].href.find('#') != std::string::npos;
      if (has_fragment) {
        u16 anchor_page = 0;
        if (book->FindChapterAnchorPage(toc_entries[i].href, &anchor_page)) {
          page = anchor_page;
          resolved_page = true;
        }
      }

      if (!resolved_page &&
          !FindLinkedDocumentStart(starts, toc_entries[i].href, &page))
        continue;

      ChapterEntry entry;
      entry.page = page;
      entry.title = Trim(toc_entries[i].title);
      entry.level = toc_entries[i].level;
      if (entry.title.empty()) {
        empty_title_count++;
        if (reporter && empty_title_count <= 3) {
          LogTocResolveDecision(reporter, i, toc_entries[i], entry.title, "",
                                "skip-empty-title",
                                true, entry.page, " raw-empty");
        }
        continue;
      }
      // Two whole documents on one page under one name are one entry twice.
      if (!has_fragment &&
          !listed.insert(std::make_pair(page, entry.title)).second)
        continue;
      resolved.push_back(entry);
    }

    if (!resolved.empty()) {
      book->ClearChapters();
      for (size_t i = 0; i < resolved.size(); i++)
        book->AddChapter(resolved[i].page, resolved[i].title, resolved[i].level);
      if (reporter)
        LogResolvedChapterSamples(reporter, "TOC package chapters", resolved,
                                  5);
    }
  }
  ClampChaptersToLastPage(book);

  if (reporter) {
    char msg[96];
    snprintf(msg, sizeof(msg), "EPUB: toc entries=%u chapters=%u",
             (unsigned)toc_entries.size(),
             (unsigned)book->GetChapters().size());
    DBG_LOG(reporter, msg);
    DBG_LOG(reporter, "EPUB: TOC resolve end");
  }
}

namespace {

// How each contents entry found its page.
struct TocMatchCounts {
  // By following its link.
  size_t anchor = 0;
  size_t exact = 0;
  size_t document = 0;
  size_t lower_case = 0;
  size_t file_name = 0;
  size_t proxy = 0;
  // By looking for its title.
  size_t heading = 0;
  size_t title = 0;
  size_t title_in_book = 0; // part of `title`
  // Not used.
  size_t unmatched = 0;
  size_t unmatched_fragments = 0; // part of `unmatched`
  size_t duplicated = 0;

  size_t Direct() const {
    return anchor + exact + document + lower_case + file_name + proxy;
  }
  size_t Heuristic() const { return heading + title; }
};

TocQuality RateToc(const TocMatchCounts &counts, size_t resolved,
                   size_t entries) {
  if (counts.Heuristic() == 0 && counts.unmatched == 0)
    return TOC_QUALITY_STRONG;
  if (counts.Heuristic() >= resolved / 2 || counts.unmatched >= entries / 3)
    return TOC_QUALITY_HEURISTIC;
  return TOC_QUALITY_MIXED;
}

const char *TocQualityName(TocQuality quality) {
  return quality == TOC_QUALITY_STRONG  ? "strong"
         : quality == TOC_QUALITY_MIXED ? "mixed"
                                        : "heuristic";
}

// Finds the page of every contents entry. Each one goes through the ways
// below in order, from the most reliable to the least, until one works.
class TocResolver {
public:
  TocResolver(unzFile uf, Book *book, const std::vector<toc_entry_t> &entries,
              const std::map<std::string, u16> &page_start_by_href,
              IStatusReporter *reporter)
      : uf_(uf), book_(book), entries_(entries), starts_(page_start_by_href),
        headings_(book->GetChapters()), page_count_(book->GetPageCount()),
        reporter_(reporter) {}

  std::vector<ChapterEntry> Run() {
    // Keeps the contents menu and its memory bounded.
    const size_t kMaxChapters = 512;
    std::vector<ChapterEntry> chapters;
    for (size_t i = 0; i < entries_.size() && chapters.size() < kMaxChapters;
         i++) {
      ChapterEntry chapter;
      if (ResolveEntry(i, &chapter))
        chapters.push_back(chapter);
    }
    return chapters;
  }

  const TocMatchCounts &Counts() const { return counts_; }
  const std::vector<std::string> &UnmatchedSamples() const {
    return unmatched_samples_;
  }

private:
  struct Target {
    bool found = false;
    u16 page = 0;
    // Only the start of the linked document is known, not the place in it.
    bool document_start = false;
    std::string document;
    const char *method = "skip-empty-raw"; // for the log

    void Set(u16 where, const char *how) {
      found = true;
      page = where;
      document_start = false;
      method = how;
    }
    void SetDocumentStart(u16 where, const std::string &name, const char *how) {
      Set(where, how);
      document_start = true;
      document = name;
    }
  };

  bool ResolveEntry(size_t index, ChapterEntry *chapter) {
    const toc_entry_t &entry = entries_[index];
    const std::string title = Trim(entry.title);
    Target target;
    if (title.empty()) {
      LogProblem(index, "", "", target.method, false, 0, " raw-empty");
      return false;
    }
    std::string search_title = NormalizeTocTitle(title);
    if (search_title.empty()) {
      search_title = title;
      target.method = "norm-fallback-raw";
      LogTitleWithoutText(title);
    }

    const bool has_fragment = entry.href.find('#') != std::string::npos;
    bool anchor_missing = false;
    if (has_fragment && !FindAnchor(entry, &target)) {
      anchor_missing = true;
      target.method = "anchor-miss";
    }
    if (!target.found)
      FindDocument(entry, &target);
    if (anchor_missing && target.found && target.document_start &&
        !FollowIndexDocument(entry, &target) &&
        !FindHeading(search_title, &target))
      FindTitle(index, search_title, &target);

    if (!target.found) {
      counts_.unmatched++;
      if (has_fragment)
        counts_.unmatched_fragments++;
      LogProblem(index, title, search_title, target.method, false, 0,
                 anchor_missing ? " anchor-miss" : "");
      return false;
    }
    // Sections of one document may share a page. Two whole documents on the
    // same page are the same entry twice.
    if (!has_fragment && !document_pages_.insert(target.page).second) {
      counts_.duplicated++;
      LogProblem(index, title, search_title, "skip-dup-page", true, target.page,
                 "");
      return false;
    }

    chapter->page = target.page;
    chapter->title = title;
    chapter->level = entry.level;
    const size_t kLoggedDecisions = 8;
    if (reporter_ && index < kLoggedDecisions)
      LogTocResolveDecision(reporter_, index, entry, title, search_title,
                            target.method, true, target.page,
                            target.document_start ? " doc-start" : "");
    have_last_page_ = true;
    last_page_ = target.page;
    return true;
  }

  // The exact place, recorded while the page was laid out.
  bool FindAnchor(const toc_entry_t &entry, Target *target) {
    u16 page = 0;
    if (!book_->FindChapterAnchorPage(entry.href, &page))
      return false;
    counts_.anchor++;
    target->Set(page, "anchor");
    return true;
  }

  // The start of the linked document: as written, without the fragment,
  // ignoring case, and last by file name alone.
  bool FindDocument(const toc_entry_t &entry, Target *target) {
    const std::string href = NormalizePath(entry.href);
    if (href.empty())
      return false;
    u16 page = 0;
    if (FindPage(starts_.by_href, href, &page)) {
      counts_.exact++;
      target->Set(page, "exact");
      return true;
    }
    const std::string document =
        NormalizePath(StripFragmentAndQuery(entry.href));
    if (!document.empty() && FindPage(starts_.by_href, document, &page)) {
      counts_.document++;
      target->SetDocumentStart(page, document, "nofrag");
      return true;
    }
    const std::string lower_href = ToLowerAscii(href);
    if (FindPage(starts_.by_lower_href, lower_href, &page)) {
      counts_.lower_case++;
      target->Set(page, "lower");
      return true;
    }
    const std::string lower_document = ToLowerAscii(document);
    if (FindPage(starts_.by_lower_href, lower_document, &page)) {
      counts_.lower_case++;
      target->SetDocumentStart(page, lower_document, "lower-nofrag");
      return true;
    }
    const std::string name = BasenamePath(lower_href);
    if (!name.empty() && FindPage(starts_.by_file_name, name, &page)) {
      counts_.file_name++;
      target->Set(page, "basename");
      return true;
    }
    return false;
  }

  // Some books link to a line of their own index page, and that line links to
  // the chapter.
  bool FollowIndexDocument(const toc_entry_t &entry, Target *target) {
    if (!PathLooksLikeTocDocForFallback(target->document))
      return false;
    std::string href;
    u16 page = 0;
    if (!LookupTocProxyHref(uf_, target->document,
                            ExtractHrefFragment(entry.href), &index_links_,
                            &index_documents_read_, &href, reporter_) ||
        !ResolveTocProxyTarget(book_, href, starts_.by_href, &page))
      return false;
    counts_.proxy++;
    target->Set(page, "proxy");
    return true;
  }

  // A heading with this title, not before the previous entry.
  bool FindHeading(const std::string &title, Target *target) {
    u16 from = target->page;
    if (have_last_page_ && last_page_ > from)
      from = last_page_;
    u16 page = 0;
    if (!FindChapterPageFromParsedHeadings(headings_, title, from, &page))
      return false;
    counts_.heading++;
    target->Set(page, "heading-fallback");
    return true;
  }

  // The title in the text of the linked document. If that is the book's index,
  // every title is in it, so the text after it is searched instead.
  void FindTitle(size_t index, const std::string &title, Target *target) {
    const bool linked_to_index =
        PathLooksLikeTocDocForFallback(target->document);
    u16 page = 0;
    const bool found =
        linked_to_index
            ? FindTitleAfterIndex(index, title, target->page, &page)
            : FindTocTitlePageInDocRange(book_, target->page, starts_.pages,
                                         title, &page);
    if (found) {
      counts_.title++;
      if (linked_to_index)
        counts_.title_in_book++;
      target->page = page;
      target->method = linked_to_index ? "title-global" : "title-doc";
      return;
    }
    if (unmatched_samples_.size() < 3)
      unmatched_samples_.push_back(entries_[index].href + " | " + title);
    // The start of the document is close enough, but not when it is the index:
    // the entry would lead back to the list of chapters.
    if (linked_to_index) {
      target->found = false;
      target->method = "skip-toc-doc-unmatched";
    }
  }

  bool FindTitleAfterIndex(size_t index, const std::string &title,
                           u16 index_page, u16 *page) {
    u16 from = (u16)(index_page + 1);
    if (have_last_page_ && page_count_ > 0) {
      const u16 after_last = last_page_ + 1 < page_count_
                                 ? (u16)(last_page_ + 1)
                                 : last_page_;
      from = std::max(from, after_last);
    }
    const u16 end = TitleSearchEnd(index, from);
    return FindTocTitlePageGlobal(book_, title, from, page, false, end) ||
           (end < page_count_ && FindTocTitlePageGlobal(book_, title, from, page,
                                                        false, page_count_));
  }

  // First search near the expected page: a title is often quoted much later.
  // If the entries left were spread evenly, the next one would be within one
  // share of the pages left; four shares allow for uneven chapters.
  u16 TitleSearchEnd(size_t index, u16 from) const {
    const size_t kShares = 4;
    const u16 kMinPages = 24;
    const u16 kMaxPages = 128; // each page searched costs time
    if (page_count_ == 0 || from >= page_count_)
      return page_count_;
    const size_t entries_left = entries_.size() - index;
    const size_t share =
        std::max<size_t>(1, (size_t)(page_count_ - from) / entries_left);
    const u16 window = std::max(
        kMinPages, std::min(kMaxPages, (u16)(share * kShares)));
    return (u16)std::min<unsigned int>(page_count_, (unsigned int)from + window);
  }

  void LogProblem(size_t index, const std::string &title,
                  const std::string &search_title, const char *method,
                  bool found, u16 page, const char *note) {
    const size_t kLoggedProblems = 6;
    if (!reporter_ || logged_problems_ >= kLoggedProblems)
      return;
    LogTocResolveDecision(reporter_, index, entries_[index], title,
                          search_title, method, found, page, note);
    logged_problems_++;
  }

  void LogTitleWithoutText(const std::string &title) {
    titles_without_text_++;
    if (!reporter_ || titles_without_text_ > 3)
      return;
    char msg[160];
    const std::string clip = ClipForDiag(title, 100);
    snprintf(msg, sizeof(msg), "EPUB: TOC title normalize fallback [%u]=%s",
             titles_without_text_, clip.c_str());
    DBG_LOG(reporter_, msg);
  }

  unzFile uf_;
  Book *book_;
  const std::vector<toc_entry_t> &entries_;
  const DocumentStarts starts_;
  const std::vector<ChapterEntry> headings_;
  const u16 page_count_;
  IStatusReporter *reporter_;
  TocMatchCounts counts_;
  std::set<u16> document_pages_;
  std::map<std::string, std::map<std::string, std::string>> index_links_;
  std::set<std::string> index_documents_read_;
  bool have_last_page_ = false;
  u16 last_page_ = 0;
  std::vector<std::string> unmatched_samples_;
  size_t logged_problems_ = 0;
  unsigned titles_without_text_ = 0;
};

void LogTocResult(IStatusReporter *reporter, Book *book,
                  const TocResolver &resolver, size_t entries) {
  const TocMatchCounts &counts = resolver.Counts();
  char msg[192];
  snprintf(msg, sizeof(msg), "EPUB: toc entries=%u chapters=%u",
           (unsigned)entries, (unsigned)book->GetChapters().size());
  DBG_LOG(reporter, msg);
  snprintf(msg, sizeof(msg),
           "EPUB: TOC map stats anchor=%u exact=%u nofrag=%u lower=%u "
           "base=%u proxy=%u headfb=%u titlefb=%u titleg=%u skip=%u dup=%u",
           (unsigned)counts.anchor, (unsigned)counts.exact,
           (unsigned)counts.document, (unsigned)counts.lower_case,
           (unsigned)counts.file_name, (unsigned)counts.proxy,
           (unsigned)counts.heading, (unsigned)counts.title,
           (unsigned)counts.title_in_book, (unsigned)counts.unmatched,
           (unsigned)counts.duplicated);
  DBG_LOG(reporter, msg);
  snprintf(msg, sizeof(msg),
           "EPUB: TOC quality=%s direct=%u heuristic=%u unresolved=%u",
           TocQualityName(book->GetTocQuality()), (unsigned)counts.Direct(),
           (unsigned)counts.Heuristic(), (unsigned)counts.unmatched);
  DBG_LOG(reporter, msg);

  if (counts.unmatched_fragments > 0) {
    snprintf(msg, sizeof(msg),
             "EPUB: TOC fragments unresolved=%u anchor_map=%u titlefb=%u",
             (unsigned)counts.unmatched_fragments,
             (unsigned)book->GetChapterAnchorCount(), (unsigned)counts.title);
    DBG_LOG(reporter, msg);
    const std::vector<std::string> &samples = resolver.UnmatchedSamples();
    for (size_t i = 0; i < samples.size(); i++) {
      const std::string clipped = ClipForDiag(samples[i], 100);
      snprintf(msg, sizeof(msg), "EPUB: TOC unresolved href[%u]=%s",
               (unsigned)i, clipped.c_str());
      DBG_LOG(reporter, msg);
    }
  }
  DBG_LOG(reporter, "EPUB: TOC resolve end");
}

} // namespace

int epub_resolve_toc(Book *book, std::string filepath) {
  if (!book || filepath.empty())
    return 1;
  if (book->format != FORMAT_EPUB)
    return 2;
  if (book->GetChapters().empty())
    return 3;

  const EpubDeps deps = BuildEpubDeps(book);
  IStatusReporter *reporter = deps.reporter;
  if (reporter)
    DBG_LOG(reporter, "EPUB: TOC resolve begin");
  if (reporter)
    DBG_LOG(reporter, "EPUB: TOC open zip begin");

  unzFile uf = unzOpen(filepath.c_str());
  if (!uf)
    return 4;
  if (reporter)
    DBG_LOG(reporter, "EPUB: TOC open zip ok");

  epub_data_t parsedata;
  std::string opf_folder;
  if (reporter)
    DBG_LOG(reporter, "EPUB: TOC package load begin");
  int rc = LoadEpubPackageData(uf, book, &parsedata, &opf_folder, deps);
  if (rc != 0) {
    if (reporter) {
      char msg[96];
      snprintf(msg, sizeof(msg), "EPUB: TOC package load fail rc=%d", rc);
      DBG_LOG(reporter, msg);
    }
    epub_data_delete(&parsedata);
    unzClose(uf);
    return rc;
  }
  if (reporter)
    DBG_LOG(reporter, "EPUB: TOC package load ok");

  std::map<std::string, u16> page_start_by_href;
  if (reporter)
    DBG_LOG(reporter, "EPUB: TOC map build begin");
  BuildPageStartMapFromPackage(parsedata, opf_folder, book,
                               &page_start_by_href);
  if (reporter) {
    char msg[96];
    snprintf(msg, sizeof(msg), "EPUB: TOC map build ok size=%u",
             (unsigned)page_start_by_href.size());
    DBG_LOG(reporter, msg);
  }

  std::vector<toc_entry_t> toc_entries;
  if (reporter)
    DBG_LOG(reporter, "EPUB: TOC entries load begin");
  bool loaded =
      LoadTocEntriesFromPackage(uf, parsedata, opf_folder, &toc_entries,
                                reporter);
  if (reporter) {
    char msg[96];
    snprintf(msg, sizeof(msg), "EPUB: TOC entries load end loaded=%u count=%u",
             loaded ? 1u : 0u, (unsigned)toc_entries.size());
    DBG_LOG(reporter, msg);
  }
  if (reporter && loaded && !toc_entries.empty())
    LogTocEntrySamples(reporter, "TOC deferred load", toc_entries, 5);
  if (!loaded) {
    if (reporter)
      DBG_LOG(reporter, "EPUB: TOC resolve end (no entries)");
    epub_data_delete(&parsedata);
    unzClose(uf);
    return 5;
  }

  TocResolver resolver(uf, book, toc_entries, page_start_by_href, reporter);
  const std::vector<ChapterEntry> resolved = resolver.Run();

  if (resolved.empty()) {
    if (reporter)
      DBG_LOG(reporter, "EPUB: TOC resolve end (unmatched)");
    epub_data_delete(&parsedata);
    unzClose(uf);
    return 6;
  }

  book->ClearChapters();
  for (size_t i = 0; i < resolved.size(); i++) {
    book->AddChapter(resolved[i].page, resolved[i].title, resolved[i].level);
  }
  ClampChaptersToLastPage(book);
  const TocMatchCounts &counts = resolver.Counts();
  book->SetTocConfidence(RateToc(counts, resolved.size(), toc_entries.size()),
                         (u16)counts.Direct(), (u16)counts.Heuristic(),
                         (u16)counts.unmatched);
  if (reporter) {
    LogResolvedChapterSamples(reporter, "TOC resolved chapters", resolved, 6);
    LogTocResult(reporter, book, resolver, toc_entries.size());
  }

  epub_data_delete(&parsedata);
  unzClose(uf);
  return 0;
}
