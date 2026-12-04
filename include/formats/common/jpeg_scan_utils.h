#pragma once

#include <stddef.h>
#include <vector>

namespace jpeg_scan_utils {

// Progressive JPEG (SOF2) files store every block's DC coefficient in their
// first scans; AC scans only add detail inside each 8x8 block. A 1/8 scaled
// decode needs nothing but DC, yet libjpeg still has to entropy-decode every
// AC scan of a progressive file before it can output anything.
//
// Builds a copy of `data` without its AC scans (Ss > 0), keeping all markers,
// tables and DC scans (first and refinement), terminated by EOI. Decoding the
// result at 1/8 scale gives the DC image of the original.
//
// Returns false and leaves `out` empty when the input is not a progressive
// JPEG, is malformed, has no AC scan to drop, or lacks a DC scan for any
// frame component.
bool BuildProgressiveDcOnlyJpeg(const unsigned char *data, size_t size,
                                std::vector<unsigned char> *out);

} // namespace jpeg_scan_utils
