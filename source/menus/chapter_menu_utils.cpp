#include "menus/chapter_menu_utils.h"

#include <stddef.h>

namespace chapter_menu_utils {

uint16_t FindChapterIndexForPage(const std::vector<uint16_t> &chapter_pages,
                                 uint16_t current_page) {
  // The last start not past the page. Entries may be out of reading order.
  size_t selected = 0;
  bool found = false;
  for (size_t i = 0; i < chapter_pages.size(); i++) {
    if (chapter_pages[i] > current_page ||
        (found && chapter_pages[i] < chapter_pages[selected]))
      continue;
    selected = i;
    found = true;
  }
  return (uint16_t)selected;
}

} // namespace chapter_menu_utils
