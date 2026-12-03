// SPDX-License-Identifier: AGPL-3.0-or-later

#include "formats/pdf/pdf_cover_utils.h"

#include "book/cover_layout_constants.h"
#include "formats/mupdf/mupdf_common.h"
#include "formats/mupdf/mupdf_render.h"
#include "formats/mupdf/mupdf_render_policy_utils.h"
#include "shared/app_flow_utils.h"
#include "shared/aspect_fit_utils.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstddef>

namespace pdf_cover {
namespace {

struct Memory {
  size_t bytes;
  size_t peak;
  Memory() : bytes(0), peak(0) {}
};
union Header {
  size_t bytes;
  std::max_align_t alignment;
};
size_t g_last_peak = 0;

void Free(void *context, void *ptr) {
  if (!ptr)
    return;
  Memory &memory = *static_cast<Memory *>(context);
  Header *head = static_cast<Header *>(ptr) - 1;
  memory.bytes -= head->bytes;
  free(head);
}

void *Resize(void *context, void *ptr, size_t bytes) {
  if (!bytes) {
    Free(context, ptr);
    return NULL;
  }
  Memory &memory = *static_cast<Memory *>(context);
  Header *head = ptr ? static_cast<Header *>(ptr) - 1 : NULL;
  const size_t old = head ? head->bytes : 0;
  if (bytes > kCoverMemoryLimit - sizeof(Header) ||
      bytes + sizeof(Header) > kCoverMemoryLimit - (memory.bytes - old))
    return NULL;
  const size_t total = bytes + sizeof(Header);
  Header *next = static_cast<Header *>(realloc(head, total));
  if (!next)
    return NULL;
  next->bytes = total;
  memory.bytes = memory.bytes - old + total;
  memory.peak = std::max(memory.peak, memory.bytes);
  return next + 1;
}

void *Allocate(void *context, size_t bytes) {
  return Resize(context, NULL, bytes);
}

inline uint32_t Expand5(uint32_t v) { return (v << 3) | (v >> 2); }
inline uint32_t Expand6(uint32_t v) { return (v << 2) | (v >> 4); }

// Overlap of [a0,a1) and [b0,b1).
inline uint64_t Overlap(uint64_t a0, uint64_t a1, uint64_t b0, uint64_t b1) {
  const uint64_t lo = std::max(a0, b0);
  const uint64_t hi = std::min(a1, b1);
  return hi > lo ? hi - lo : 0;
}

} // namespace

float ComputeCoverRenderScale(float page_width, float page_height) {
  if (!(page_width > 0.0f) || !(page_height > 0.0f))
    return 0.0f;
  const float box_w = (float)cover_layout::kBrowserCoverThumbWidth;
  const float box_h = (float)cover_layout::kBrowserCoverThumbHeight;
  const float fit = std::min(box_w / page_width, box_h / page_height);
  float scale = fit * 2.0f;
  const double max_pixels = (double)(2.0f * box_w) * (double)(2.0f * box_h) * 1.05;
  const double pixels =
      (double)page_width * scale * (double)page_height * scale;
  if (pixels > max_pixels)
    scale = (float)((double)scale * std::sqrt(max_pixels / pixels));
  return scale > 0.0f ? scale : 0.0f;
}

bool BoxDownscaleRgb565(const uint16_t *src, int src_w, int src_h,
                        uint16_t *dst, int dst_w, int dst_h) {
  if (!src || !dst || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0)
    return false;
  const uint64_t sw = (uint64_t)src_w, sh = (uint64_t)src_h;
  const uint64_t dw = (uint64_t)dst_w, dh = (uint64_t)dst_h;
  for (uint64_t y = 0; y < dh; y++) {
    // Axis length sh*dh: dst row covers [y*sh,(y+1)*sh), src row j covers
    // [j*dh,(j+1)*dh).
    const uint64_t y0 = y * sh, y1 = y0 + sh;
    const uint64_t j0 = y0 / dh;
    const uint64_t j1 = std::min(sh - 1, (y1 - 1) / dh);
    for (uint64_t x = 0; x < dw; x++) {
      const uint64_t x0 = x * sw, x1 = x0 + sw;
      const uint64_t i0 = x0 / dw;
      const uint64_t i1 = std::min(sw - 1, (x1 - 1) / dw);
      uint64_t r = 0, g = 0, b = 0;
      for (uint64_t j = j0; j <= j1; j++) {
        const uint64_t wy = Overlap(y0, y1, j * dh, (j + 1) * dh);
        for (uint64_t i = i0; i <= i1; i++) {
          const uint64_t w = wy * Overlap(x0, x1, i * dw, (i + 1) * dw);
          const uint32_t p = src[j * sw + i];
          r += w * Expand5((p >> 11) & 31);
          g += w * Expand6((p >> 5) & 63);
          b += w * Expand5(p & 31);
        }
      }
      const uint64_t total = sw * sh;
      const uint32_t r8 = (uint32_t)((r + total / 2) / total);
      const uint32_t g8 = (uint32_t)((g + total / 2) / total);
      const uint32_t b8 = (uint32_t)((b + total / 2) / total);
      dst[y * dw + x] =
          (uint16_t)(((r8 >> 3) << 11) | ((g8 >> 2) << 5) | (b8 >> 3));
    }
  }
  return true;
}

size_t LastCoverPeakBytes() { return g_last_peak; }

int RenderPdfCoverThumbnail(const std::string &path,
                            std::vector<uint16_t> *out, int *out_w,
                            int *out_h) {
  if (path.empty() || !out || !out_w || !out_h)
    return 1;

  InitMuPdfLocks();
  Memory memory;
  fz_alloc_context allocator = {&memory, Allocate, Resize, Free};
  fz_context *ctx =
      fz_new_context(&allocator, &g_mupdf_locks_ctx, 4u * 1024u * 1024u);
  g_last_peak = 0;
  if (!ctx)
    return 2;

  fz_set_aa_level(ctx, kMuPdfAaLevel);

  fz_document *doc = NULL;
  int rc = 0;
  fz_var(doc);
  fz_try(ctx) {
    fz_register_document_handlers(ctx);
    doc = fz_open_document(ctx, path.c_str());
    if (!doc)
      fz_throw(ctx, FZ_ERROR_FORMAT, "unable to open document");
    if (fz_needs_password(ctx, doc))
      rc = 3;
  }
  fz_catch(ctx) {
    fz_ignore_error(ctx);
    if (rc == 0)
      rc = 4;
  }

  RenderedMuPdfBitmap rendered;
  if (rc == 0) {
    float page_width = 0.0f, page_height = 0.0f;
    int xobject_count = 0;
    size_t content_bytes = 0;
    if (!QueryMuPdfPageMetrics(ctx, doc, 0, &page_width, &page_height) ||
        page_width <= 0.0f || page_height <= 0.0f) {
      rc = 5;
    } else if (EstimateMuPdfPageRenderComplexity(ctx, doc, 0, &xobject_count,
                                                 &content_bytes) &&
               mupdf_render_policy_utils::ShouldSkipPdfPageRender(
                   app_flow_utils::MuPdfDocumentKind::Pdf, xobject_count,
                   content_bytes)) {
      rc = 8;
    } else {
      const float scale = ComputeCoverRenderScale(page_width, page_height);
      if (!(scale > 0.0f) ||
          !RenderMuPdfBitmap(ctx, doc, 0, scale, &rendered, NULL, NULL, NULL,
                             NULL, NULL, NULL, "pdf.cover") ||
          rendered.width <= 0 || rendered.height <= 0 ||
          rendered.pixels.empty())
        rc = 6;
    }
  }
  fz_drop_document(ctx, doc);
  fz_drop_context(ctx);
  g_last_peak = memory.peak;
  if (rc != 0)
    return rc;

  const aspect_fit_utils::Placement placement = aspect_fit_utils::FitInsideBox(
      0, 0, cover_layout::kBrowserCoverThumbWidth,
      cover_layout::kBrowserCoverThumbHeight, rendered.width, rendered.height,
      false);
  const int dst_w = placement.width, dst_h = placement.height;
  if (dst_w <= 0 || dst_h <= 0)
    return 7;
  out->assign((size_t)dst_w * (size_t)dst_h, 0);
  if (!BoxDownscaleRgb565(rendered.pixels.data(), rendered.width,
                          rendered.height, out->data(), dst_w, dst_h))
    return 7;
  *out_w = dst_w;
  *out_h = dst_h;
  return 0;
}

} // namespace pdf_cover
