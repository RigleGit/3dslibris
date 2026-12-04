/*
    3dslibris - chapter_menu.h
    New 3DS menu module by Rigle.

    Summary:
    - Concrete paged list menu for EPUB table-of-contents entries.
    - Supports direct targets and approximate fallback page resolution.
*/

#pragma once

#include "menus/paged_list_menu.h"
#include <3ds.h>
#include <string>
#include <vector>

class ChapterMenu : public PagedListMenu {
public:
  ChapterMenu(class App *app);
  ~ChapterMenu();
  void SelectChapterForPage(u16 current_page);
  void HandleInput(const FrameInput &input) override;
  // True while the page of the selected entry is still being searched.
  bool IsResolvingTarget() const { return approx_pending_; }

private:
  void BuildEntries(class Book *book, class Text *text,
                    std::vector<std::string> &labels,
                    std::vector<u16> &pages) override;
  int EntryIndent(size_t index) const override;
  bool ResolveTargetPage(u16 index, u16 *page_out) override;

  bool approx_pending_ = false;
  unsigned approx_index_ = 0, approx_cursor_ = 0, approx_end_ = 0, approx_phase_ = 0;
  unsigned approx_session_ = 0;
  int approx_best_score_ = -100000;
  u16 approx_best_page_ = 0;
  std::string approx_query_;
  std::vector<std::string> entry_titles;
  std::vector<u16> entry_pages;
  std::vector<u8> entry_levels;
  std::vector<int> approx_page_cache;
};
