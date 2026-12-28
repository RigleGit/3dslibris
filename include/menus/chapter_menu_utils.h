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

// A chapter's stored page is where its heading was laid out, except in MOBI/KF8
// without a strong TOC, where it is estimated from the text position. Searching
// the pages for an exact title again can only move it, for instance onto the
// book's own list of contents.
bool ShouldApproximateTarget(bool mobi_family, bool strong_toc);

} // namespace chapter_menu_utils
