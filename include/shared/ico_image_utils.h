#pragma once

#include <cstddef>
#include <vector>

// Reader for Windows .ico files (untrusted input). Only icon type 1 is
// accepted. Entries hold either a PNG (decoded by the regular image decoder)
// or an uncompressed DIB (BI_RGB, 1/4/8/24/32 bpp), decoded here.
namespace ico_image_utils {

// Largest DIB edge accepted; the ICO format itself cannot store more.
const int kMaxDibDimension = 256;
// Directory entries examined; ICO files rarely hold more than a dozen.
const size_t kMaxEntries = 64;

struct Entry {
  int width;  // declared in the directory, 0 meaning 256; used for ordering
  int height;
  int bpp;
  size_t offset; // payload position, validated against the file size
  size_t size;
};

// True if the data starts with a valid ICONDIR (reserved 0, type 1, at least
// one entry) whose directory fits in the data.
bool IsIco(const unsigned char *data, size_t size);

// Fills entries with the directory entries whose payload lies completely
// inside the data, best first (largest area, then highest bit depth).
// Returns the number of entries; 0 for anything that is not a valid ICO.
size_t ParseDirectory(const unsigned char *data, size_t size,
                      std::vector<Entry> *entries);

// True if the bytes start with the PNG signature.
bool HasPngSignature(const unsigned char *data, size_t size);

// Decodes the DIB payload described by `entry`, located inside the complete
// file data[0, size), to tightly packed RGB888 composited over white (AND
// mask, or the alpha channel for 32 bpp), top row first. Returns memory
// allocated with new[] (caller frees with delete[]), or NULL for malformed or
// unsupported data. Every read is bounded by `size`.
unsigned char *DecodeDib(const unsigned char *data, size_t size,
                         const Entry &entry, int *width, int *height);

} // namespace ico_image_utils
