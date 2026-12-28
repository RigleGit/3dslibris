/*
    3dslibris - chapter_menu.h
    New 3DS menu module by Rigle.

    Summary:
    - Concrete paged list menu for EPUB table-of-contents entries.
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


private:
  void BuildEntries(class Book *book, class Text *text,
                    std::vector<std::string> &labels,
                    std::vector<u16> &pages) override;
  int EntryIndent(size_t index) const override;

  std::vector<u16> entry_pages;
  std::vector<u8> entry_levels;
};
