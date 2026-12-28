#include "menus/chapter_menu_utils.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

void ExpectEq(const char *label, uint16_t actual, uint16_t expected) {
  if (actual != expected)
    Fail(std::string(label) + ": unexpected chapter index");
}

} // namespace

int main() {
  std::vector<uint16_t> pages;
  pages.push_back(0);
  pages.push_back(4);
  pages.push_back(10);
  pages.push_back(16);

  ExpectEq("selects first chapter at start",
           chapter_menu_utils::FindChapterIndexForPage(pages, 0), 0);
  ExpectEq("selects containing chapter between starts",
           chapter_menu_utils::FindChapterIndexForPage(pages, 7), 1);
  ExpectEq("selects exact chapter start",
           chapter_menu_utils::FindChapterIndexForPage(pages, 10), 2);
  ExpectEq("selects last chapter after final start",
           chapter_menu_utils::FindChapterIndexForPage(pages, 99), 3);
  ExpectEq("empty list falls back to first row",
           chapter_menu_utils::FindChapterIndexForPage(
               std::vector<uint16_t>(), 12),
           0);

  // Idle frames reach the menu only while an entry is being resolved.
  if (chapter_menu_utils::ShouldHandleMenuFrame(0, false))
    Fail("idle frame without a pending resolve is skipped");
  if (!chapter_menu_utils::ShouldHandleMenuFrame(0, true))
    Fail("idle frame is handled while the target page is being resolved");
  if (!chapter_menu_utils::ShouldHandleMenuFrame(1, false))
    Fail("a key edge is always handled");
  if (!chapter_menu_utils::ShouldHandleMenuFrame(1, true))
    Fail("a key edge during a pending resolve is handled");

  // Only MOBI/KF8 pages can be estimates, and not those of a strong TOC.
  if (chapter_menu_utils::ShouldApproximateTarget(true, true))
    Fail("strong MOBI TOC pages are exact and are not searched again");
  if (!chapter_menu_utils::ShouldApproximateTarget(true, false))
    Fail("mixed MOBI TOC pages may be refined");
  if (chapter_menu_utils::ShouldApproximateTarget(false, true) ||
      chapter_menu_utils::ShouldApproximateTarget(false, false))
    Fail("other formats use the stored page");

  return 0;
}
