#pragma once

#include "book/book.h"
#include "formats/common/fixed_layout_bitmap_cache.h"
#include "formats/common/fixed_layout_gpu_renderer.h"
#include "formats/common/fixed_layout_preview_panel.h"
#include "formats/common/fixed_layout_viewport_utils.h"
#include "formats/mupdf/mupdf_mosaic.h"
#include "shared/app_flow_utils.h"
#include "shared/status_reporter.h"

#include <vector>
#include <memory>

struct Book::MuPdfState {
  struct BitmapCache : fixed_layout_bitmap_cache::Base {
    uint64_t generation = 0;
    fixed_layout_gpu::TextureCache gpu;
    std::unique_ptr<u16[]> native_pixels;
    const u16 *PixelData() const {
      return native_pixels ? native_pixels.get() : pixels.data();
    }
    size_t PixelCount() const {
      return native_pixels ? (size_t)bitmap_width * (size_t)bitmap_height : pixels.size();
    }
    float left;
    float top;
    float width;
    float height;

    BitmapCache()
        : Base(), left(0.0f), top(0.0f), width(1.0f),
          height(1.0f) {}
  };

  bool wide_top_screen;
  int target_top_width;
  int target_top_height;
  int target_bottom_width;
  int target_bottom_height;
  fz_context *ctx;
  fz_document *doc;
  fz_outline *outline;
  u16 page_count;
  float page_width;
  float page_height;
  std::vector<float> page_width_cache;
  std::vector<float> page_height_cache;
  std::vector<u8> page_metrics_valid;
  // 0: unchecked, 1: render allowed, 2: over the PDF complexity limit.
  std::vector<u8> page_complexity_status;
  bool is_new_3ds;
  app_flow_utils::MuPdfDocumentKind document_kind;
  bool keep_preview_cache;
  bool keep_tile_cache;
  fixed_layout_viewport_utils::ViewportState viewport;
  BitmapCache current_preview;
  fixed_layout_preview_panel::State preview_panel;
  BitmapCache current_interactive_tile;
  fz_display_list *cached_display_list;
  int cached_display_list_page;
  bool gpu_draw_failed = false;
  // Zoom changed while the cached tile still covers the new viewport: the tile
  // is drawn scaled now and re-rasterized sharp once input goes idle.
  // refine_go is set by the idle pump so the next draw (which owns the GPU
  // text context) performs the render.
  bool refine_pending = false;
  bool refine_go = false;
  mupdf_mosaic::Mosaic mosaic;
  // The overview render was skipped so the sharp top screen could present
  // first; the idle pump renders it.
  bool preview_pending = false;
  // The idle overview render failed for this page: do not defer it again.
  int preview_failed_page = -1;
  // Heap growth measured when the cached list was built (0 = unknown).
  size_t cached_display_list_bytes = 0;
  // List of the page visited before the current one, kept while heap allows.
  fz_display_list *kept_display_list = NULL;
  int kept_display_list_page = -1;
  size_t kept_display_list_bytes = 0;
  IStatusReporter *reporter;
  int page_too_complex_for_device; // page index skipped due to complexity, -1 if none
  int interactive_render_failed_page;
  int interactive_render_failed_zoom;

  MuPdfState()
      : wide_top_screen(false), target_top_width(240), target_top_height(400),
        target_bottom_width(240), target_bottom_height(320), ctx(NULL),
        doc(NULL), outline(NULL), page_count(0),
        page_width(612.0f), page_height(792.0f), page_width_cache(),
        page_height_cache(), page_metrics_valid(), is_new_3ds(false),
        document_kind(app_flow_utils::MuPdfDocumentKind::Unknown),
        keep_preview_cache(true), keep_tile_cache(false),
        viewport(),
        current_preview(), preview_panel(), current_interactive_tile(),
        cached_display_list(NULL),
        cached_display_list_page(-1), reporter(NULL),
        page_too_complex_for_device(-1), interactive_render_failed_page(-1),
        interactive_render_failed_zoom(-1) {}
};
