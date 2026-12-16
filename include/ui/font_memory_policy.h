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
// Free heap (heap_budget::FreeBytes) that must remain after the copy.
static const uint32_t kMinFreeAfterBytes = 16u * 1024u * 1024u;

// resident_bytes excludes the face being replaced.
inline bool ShouldLoadIntoMemory(size_t file_bytes, size_t resident_bytes,
                                 uint32_t free_bytes) {
  if (file_bytes == 0)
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
// The whole file when it is small enough and the free heap still leaves
// kMinFreeAfterBytes after reserving it (chunks fill lazily, but the budget is
// taken against the full size). Otherwise the Old 3DS keeps a small LRU window.
inline size_t FallbackChunkCapacity(bool is_new_3ds, size_t file_bytes,
                                    uint32_t free_bytes) {
  if (file_bytes == 0)
    return 0;
  if (file_bytes > kMaxWholeFileCacheBytes || free_bytes < kMinFreeAfterBytes ||
      (size_t)(free_bytes - kMinFreeAfterBytes) < file_bytes)
    return is_new_3ds ? 0 : kOldDeviceCacheChunks;
  return (file_bytes + kChunkBytes - 1) / kChunkBytes;
}

} // namespace font_memory
