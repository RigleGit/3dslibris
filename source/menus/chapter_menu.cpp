/*
    3dslibris - chapter_menu.cpp
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Summary:
    - Builds chapter/index rows from resolved TOC metadata.
    - Opens each entry on the page the book's preparation stored for it.
*/

#include "menus/chapter_menu.h"

#include "book/book.h"
#include "menus/chapter_menu_utils.h"
#include "shared/debug_log.h"
#include "ui/text.h"

namespace {

static const char *TocQualityLabel(TocQuality q) {
  switch (q) {
  case TOC_QUALITY_STRONG:
    return "index";
  case TOC_QUALITY_MIXED:
    return "index (~)";
  case TOC_QUALITY_HEURISTIC:
    return "index (approx)";
  case TOC_QUALITY_UNKNOWN:
  default:
    return "index";
  }
}

} // namespace

ChapterMenu::ChapterMenu(App *_app) : PagedListMenu(_app, "index") {}

ChapterMenu::~ChapterMenu() {}

void ChapterMenu::SelectChapterForPage(u16 current_page) {
  SelectItem((u16)chapter_menu_utils::FindChapterIndexForPage(entry_pages,
                                                              current_page));
}

void ChapterMenu::BuildEntries(Book *book, Text *text,
                               std::vector<std::string> &labels,
                               std::vector<u16> &pages) {
  if (!book)
    return;

  entry_pages.clear();

  SetHeaderTitle(TocQualityLabel(book->GetTocQuality()));

  const std::vector<ChapterEntry> &chapters = book->GetChapters();
  DBG_LOGF(status_reporter, "INDEX build fmt=%d tocq=%d entries=%u pages=%u",
           (int)book->format, (int)book->GetTocQuality(),
           (unsigned)chapters.size(), (unsigned)book->GetPageCount());
  labels.reserve(chapters.size());
  pages.reserve(chapters.size());
  entry_pages.reserve(chapters.size());

  entry_levels.clear();
  entry_levels.reserve(chapters.size());
  for (const auto &ch : chapters) {
    // The whole title is kept: the list wraps it and sizes the row for it.
    // Nested entries are marked and indented (see EntryIndent).
    labels.push_back(ch.level > 0 ? "- " + ch.title : ch.title);
    entry_levels.push_back(ch.level);
    pages.push_back(ch.page);
    entry_pages.push_back(ch.page);
  }
}

int ChapterMenu::EntryIndent(size_t index) const {
  const int level = index < entry_levels.size() ? entry_levels[index] : 0;
  return (level > 6 ? 6 : level) * 8;
}
