#pragma once

#include <stddef.h>
#include "formats/common/image_buffer.h"

// Reads only as much of an image as its size header needs.
namespace image_probe_utils {

// Returns the bytes read (0 at end of data, negative on error), at most `n`.
typedef int (*ReadFn)(void *ctx, unsigned char *dst, unsigned int n);

// Reads the start of an image in growing steps (4, 16, then 64 KiB, never
// beyond `max_bytes` or `entry_size`) and stops at the first prefix from which
// stb_image can report the dimensions. JPEG SOF, PNG IHDR and GIF headers are
// normally within the first few KiB, so a compressed archive entry is inflated
// only that far.
// Returns false on a read error or when nothing could be read.
bool ReadUntilImageInfo(ReadFn read, void *ctx, size_t entry_size,
                        size_t max_bytes, image_memory::Bytes *out);

} // namespace image_probe_utils
