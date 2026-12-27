#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace page_buffer_utils {

// Longest page the caches take. A page is laid out in 4096 words; putting
// right-to-left lines in drawing order can write style changes again. It must
// fit one cache block of 16384 words, and so must its search events.
static const unsigned kMaxStoredPageWords = 16383;

struct OwnedPageBuffer {
  std::vector<uint32_t> codepoints;
};

inline size_t RequiredPageBufferCodepoints(size_t current_capacity,
                                           size_t required_length) {
  if (required_length == 0)
    return 0;
  if (current_capacity >= required_length)
    return current_capacity;
  return required_length;
}

inline size_t RequiredPageVectorCapacity(size_t current_count,
                                         size_t current_capacity,
                                         size_t incoming_pages) {
  const size_t required_count = current_count + incoming_pages;
  if (current_capacity >= required_count)
    return current_capacity;
  return required_count;
}

inline OwnedPageBuffer AdoptPageBuffer(std::vector<uint32_t> *src) {
  OwnedPageBuffer out;
  if (src)
    out.codepoints.swap(*src);
  return out;
}

} // namespace page_buffer_utils
