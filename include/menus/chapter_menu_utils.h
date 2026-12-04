#pragma once

#include <stdint.h>
#include <vector>

namespace chapter_menu_utils {

uint16_t FindChapterIndexForPage(const std::vector<uint16_t> &chapter_pages,
                                 uint16_t current_page);

// The index menu is edge-triggered, except while a chosen entry is still being
// matched to its page: that search runs a slice per frame and only continues
// when the menu sees the idle frames too.
bool ShouldHandleMenuFrame(uint32_t keys_down, bool resolving_target);

// Entries of a strong MOBI/KF8 TOC carry exact pages (mapped directly from the
// text position of each entry). Searching the pages for the title again can
// only move them, for instance onto a contents list that repeats the title.
bool ShouldApproximateTarget(bool mobi_family, bool strong_toc);

} // namespace chapter_menu_utils
