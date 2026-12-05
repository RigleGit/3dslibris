/*
    3dslibris - font_memory_policy.h

    Summary:
    - Pure budget decision for opening primary reader faces from RAM.
    - FT_Load_Char on a stdio-backed face costs several SD seeks per glyph;
      a memory-backed face runs the same loads without file I/O.
*/

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace font_memory {

// Total font bytes kept resident for primary faces.
static const size_t kMaxTotalBytes = 2u * 1024u * 1024u;
// Free RAM (osGetMemRegionFree) that must remain after the copy.
static const uint32_t kMinFreeAfterBytes = 16u * 1024u * 1024u;

// New 3DS only. resident_bytes excludes the face being replaced.
inline bool ShouldLoadIntoMemory(bool is_new_3ds, size_t file_bytes,
                                 size_t resident_bytes, uint32_t free_bytes) {
  if (!is_new_3ds || file_bytes == 0)
    return false;
  if (resident_bytes > kMaxTotalBytes ||
      file_bytes > kMaxTotalBytes - resident_bytes)
    return false;
  if (free_bytes < kMinFreeAfterBytes)
    return false;
  return (size_t)(free_bytes - kMinFreeAfterBytes) >= file_bytes;
}

} // namespace font_memory
