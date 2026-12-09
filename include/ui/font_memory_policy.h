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

// Fallback faces: lazily filled 64 KiB chunk cache (font_chunk_stream.h).
static const size_t kChunkBytes = 64u * 1024u;
static const size_t kMaxWholeFileCacheBytes = 8u * 1024u * 1024u;
static const size_t kOldDeviceCacheChunks = 4; // 256 KiB LRU

// Chunk capacity for a fallback face; 0 means keep the plain stdio face.
// New 3DS: the whole file when it is small enough and free RAM still leaves
// kMinFreeAfterBytes after reserving it (chunks fill lazily, but the budget is
// taken against the full size). Old 3DS: a small LRU window.
inline size_t FallbackChunkCapacity(bool is_new_3ds, size_t file_bytes,
                                    uint32_t free_bytes) {
  if (file_bytes == 0)
    return 0;
  if (!is_new_3ds)
    return kOldDeviceCacheChunks;
  if (file_bytes > kMaxWholeFileCacheBytes || free_bytes < kMinFreeAfterBytes ||
      (size_t)(free_bytes - kMinFreeAfterBytes) < file_bytes)
    return 0;
  return (file_bytes + kChunkBytes - 1) / kChunkBytes;
}

} // namespace font_memory
