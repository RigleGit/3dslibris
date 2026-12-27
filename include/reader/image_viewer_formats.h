#pragma once

#include "shared/book_ext_utils.h"

namespace image_view {

// Books whose pictures the viewer can open, so also those where the status bar
// may offer it. is_mobi is Book::IsMobiFile().
inline bool SupportsViewer(const char *filename, bool is_mobi) {
  return HasExtCI(filename, ".epub") || is_mobi ||
         book_ext_utils::IsFb2Family(filename) ||
         book_ext_utils::IsDocx(filename);
}

// Status bar hint for a selected picture: A opens the viewer, X follows the
// link around it. Null when neither does anything.
inline const char *SelectedImageHint(const char *filename, bool is_mobi,
                                     bool has_link) {
  if (!SupportsViewer(filename, is_mobi))
    return has_link ? "X:link" : nullptr;
  return has_link ? "A:image X:link" : "A:image";
}

} // namespace image_view
