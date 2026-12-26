#pragma once

inline bool ShouldCloseCurrentBookForSwitch(const void *current_book,
                                            const void *selected_book) {
  return current_book && current_book != selected_book;
}
