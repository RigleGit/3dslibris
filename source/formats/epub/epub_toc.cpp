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

#include "shared/debug_log.h"
#include "formats/epub/epub_limits.h"
#include "formats/epub/epub_ncx_parser.h"
#include "formats/epub/epub_toc_diag_utils.h"
#include "formats/epub/epub_toc_package_loader_utils.h"
#include "shared/path_utils.h"
#include "shared/string_utils.h"
#include <3ds.h>
#include <map>
#include <set>
#include <stdio.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using epub_toc_diag_utils::LogResolvedChapterSamples;
using epub_toc_diag_utils::LogTocEntrySamples;
using epub_toc_diag_utils::LogTocResolveDecision;
using epub_toc_package_loader_utils::LoadTocEntriesFromPackage;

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
      add(&by_lower_href, &shared_paths, lower, start.second);
      add(&by_file_name, &shared_names, BasenamePath(lower), start.second);
    }
  }

  const std::map<std::string, u16> &by_href;
  std::unordered_map<std::string, u16> by_lower_href;
  std::unordered_map<std::string, u16> by_file_name;
};

template <typename Pages>
bool FindPage(const Pages &pages, const std::string &name, u16 *page) {
  const auto hit = pages.find(name);
  if (hit == pages.end())
    return false;
  *page = hit->second;
  return true;
}

// The start of the linked document: by its path as written, then ignoring case,
// and last by a file name only one document has.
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
