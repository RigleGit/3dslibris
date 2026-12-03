// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace pdf_cover {

// Memory ceiling for the whole MuPDF context used to render a cover.
static const size_t kCoverMemoryLimit = 12u * 1024u * 1024u;

// Scale for rendering page 1 so the result is about twice the thumbnail box
// (supersampling headroom for the box filter). There is no lower floor: a huge
// page must render small. The pixel count is also capped. Returns 0 for a
// degenerate page.
float ComputeCoverRenderScale(float page_width, float page_height);

// Area (box) average from RGB565 src to RGB565 dst. Handles non-integer ratios
// with exact fractional coverage. dst may be larger or equal to src (copy-like).
bool BoxDownscaleRgb565(const uint16_t *src, int src_w, int src_h,
                        uint16_t *dst, int dst_w, int dst_h);

// Renders page 1 of `path` into a thumbnail that fits the browser cover box.
// Returns the pdf_extract_cover result codes (0 ok, 2 ctx, 3 password,
// 4 open, 5 metrics, 6 render, 7 alloc, 8 skipped as too complex).
int RenderPdfCoverThumbnail(const std::string &path,
                            std::vector<uint16_t> *out, int *out_w,
                            int *out_h);

// Peak bytes the MuPDF allocator held during the last call (test hook).
size_t LastCoverPeakBytes();

} // namespace pdf_cover
