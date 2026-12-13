#include "formats/common/fixed_layout_gpu_upload.h"
#include "formats/mupdf/mupdf_render.h"
#include "formats/mupdf/mupdf_worker.h"
#include "formats/mupdf/mupdf_render_policy_utils.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <cmath>
#include <algorithm>
#include "shared/debug_runtime_mode.h"
#include "shared/debug_log.h"
#include "shared/fixed_layout_perf.h"
#include "formats/common/fixed_layout_mosaic_utils.h"
#include "formats/common/fixed_layout_mosaic_config.h"
#include "ui/text.h"
#include "formats/common/fixed_layout_blit_utils.h"

int test_model = 5;
Result test_cfg_result = 0;
bool test_wide = false;
u8 test_top_buffers[2][240 * 800 * 3];
u8 test_bottom_buffers[2][240 * 320 * 3];
int test_frame_slot = 0;
// Font loading is outside the raster-to-surface contract.
FontManager::FontManager(Text *) {}
FontManager::~FontManager() {}
#include "renderer_accessors.inc"
#include "viewport_blit.inc"

u16 g_gray_to_rgb565[256];
void EnsureGrayLut() {}
static bool reject_native_pixels = false;
void *operator new[](size_t bytes, const std::nothrow_t &) noexcept {
  if (reject_native_pixels) { reject_native_pixels = false; return nullptr; }
  return ::operator new[](bytes);
}

// This test exercises the legacy raster path, not the separate GPU mosaic.
bool UseMuPdfMosaic(const Book::MuPdfState *) { return false; }
#include "viewport_owner.inc"
// No worker is started in the runtime policy under test. Fail if the owner
// unexpectedly reaches a platform worker operation.
void ShutdownMuPdfWorker(Book::MuPdfState *) { assert(false); }
void LightEvent_Clear(LightEvent *) { assert(false); }
void CancelMuPdfIncrementalRenderState(Book::MuPdfState *);
bool PromoteMuPdfAdjacentSlotIfMatching(Book::MuPdfState *, int);
#include "interactive_owner.inc"

static void WritePdf(const char *path, const std::string &stream, int width, int height) {
  const std::string objects[] = {
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + std::to_string(width) + " " + std::to_string(height) + "] /Resources << >> /Contents 4 0 R >>",
    "<< /Length " + std::to_string(stream.size()) + " >>\nstream\n" + stream + "endstream"
  };
  FILE *file = fopen(path, "wb"); assert(file);
  fprintf(file, "%%PDF-1.4\n");
  long offsets[4];
  for (int i = 0; i < 4; ++i) {
    offsets[i] = ftell(file);
    fprintf(file, "%d 0 obj\n%s\nendobj\n", i + 1, objects[i].c_str());
  }
  const long xref = ftell(file);
  fprintf(file, "xref\n0 5\n0000000000 65535 f \n");
  for (long offset : offsets) fprintf(file, "%010ld 00000 n \n", offset);
  fprintf(file, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%ld\n%%%%EOF\n", xref);
  assert(fclose(file) == 0);
}

static void TestLandscapePageVisibleTile(const char *path) {
  // Two separated 60x60 squares on an apaisado page. Each must stay square
  // after pixel-aspect compensation, and panning must reveal the other one.
  WritePdf(path, "1 0 0 rg 70 90 60 60 re f\n0 0 1 rg 270 90 60 60 re f\n", 400, 240);
  fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT); assert(ctx);
  fz_register_document_handlers(ctx);
  fz_document *doc = fz_open_document(ctx, path); assert(doc);
  for (bool landscape : {false, true}) {
    Book::MuPdfState state;
    state.ctx = ctx; state.doc = doc;
    state.page_width = 400; state.page_height = 240;
    state.document_kind = app_flow_utils::MuPdfDocumentKind::Pdf;
    state.target_top_width = landscape ? 400 : 240;
    state.target_top_height = landscape ? 240 : 400;
    state.wide_top_screen = true;
    state.viewport.zoom_index = 6;
    state.viewport.center_x = 0.25f; state.viewport.center_y = 0.5f;
    assert(EnsureCurrentMuPdfInteractiveTile(&state, 0));
    auto &cache = state.current_interactive_tile;
    assert(cache.bitmap_width >= (landscape ? 798 : 238));
    assert(cache.bitmap_height >= (landscape ? 238 : 798));
    assert(cache.PixelCount() <= 1024u * 1024u);
    assert(cache.width < 1 && cache.height < 1);
    fz_display_list *interpreted = state.cached_display_list;
    assert(interpreted);
    // The portrait viewport fully contains the red square and excludes blue.
    if (!landscape) {
      const auto viewport = ComputeCurrentMuPdfViewport(&state);
      int x0 = cache.bitmap_width, x1 = -1, y0 = cache.bitmap_height, y1 = -1;
      for (int y = 0; y < cache.bitmap_height; ++y) {
        for (int x = 0; x < cache.bitmap_width; ++x) {
          const float page_x = cache.left + (x + 0.5f) * cache.width / cache.bitmap_width;
          const float page_y = cache.top + (y + 0.5f) * cache.height / cache.bitmap_height;
          if (page_x < viewport.left || page_x >= viewport.left + viewport.width ||
              page_y < viewport.top || page_y >= viewport.top + viewport.height) continue;
          const u16 pixel = cache.PixelData()[y * cache.bitmap_width + x];
          assert(pixel != 0x001F);
          if (pixel == 0xF800) { x0 = std::min(x0,x); x1 = std::max(x1,x); y0 = std::min(y0,y); y1 = std::max(y1,y); }
        }
      }
      assert(x1 >= x0 && y1 >= y0);
      assert(std::abs((x1-x0+1) * 2 - (y1-y0+1)) <= 2);
      state.viewport.center_x = 0.75f;
      assert(EnsureCurrentMuPdfInteractiveTile(&state, 0));
      bool blue = false;
      const auto panned = ComputeCurrentMuPdfViewport(&state);
      for (int y = 0; y < cache.bitmap_height; ++y) {
        for (int x = 0; x < cache.bitmap_width; ++x) {
          const float page_x = cache.left + (x + 0.5f) * cache.width / cache.bitmap_width;
          const float page_y = cache.top + (y + 0.5f) * cache.height / cache.bitmap_height;
          if (page_x < panned.left || page_x >= panned.left + panned.width ||
              page_y < panned.top || page_y >= panned.top + panned.height) continue;
          const u16 pixel = cache.PixelData()[y * cache.bitmap_width + x];
          assert(pixel != 0xF800);
          blue |= pixel == 0x001F;
        }
      }
      assert(blue);
      assert(state.cached_display_list == interpreted);
    }
    // Preserve native density with a bounded full raster when it fits, and
    // retain visible tiles at higher zoom instead of allocating the full page.
    for (int zoom : {3,4,5,6}) {
      state.viewport.zoom_index = zoom;
      assert(EnsureCurrentMuPdfInteractiveTile(&state, 0));
      if (cache.width == 1 && cache.height == 1) {
        assert(cache.PixelCount() <= 1024u * 1024u);
      } else {
        assert(cache.bitmap_width >= (landscape ? 798 : 238));
        const int portrait_heights[] = {432,576,800,800};
        assert(cache.bitmap_height >= (landscape ? 238 : portrait_heights[zoom-3] - 2));
        assert(cache.PixelCount() <= 1024u * 1024u);
      }
    }
    ResetBitmapCache(&cache);
    state.viewport.zoom_index = 6;
    reject_native_pixels = true;
    assert(EnsureCurrentMuPdfInteractiveTile(&state, 0));
    // The expanded allocation failed; retry the visible tile at native density.
    assert(cache.width < 1 && cache.height < 1);
    assert(std::abs(cache.bitmap_width - (landscape ? 800 : 240)) <= 2);
    assert(std::abs(cache.bitmap_height - (landscape ? 240 : 800)) <= 2);
    assert(state.cached_display_list == interpreted);
    // Switching to 400 retains at least viewport density within the budget.
    ResetBitmapCache(&cache);
    state.wide_top_screen = false;
    assert(EnsureCurrentMuPdfInteractiveTile(&state, 0));
    assert(cache.bitmap_width >= state.target_top_width - 2);
    assert(cache.bitmap_height >= state.target_top_height - 2);
    assert(cache.PixelCount() <= 1024u * 1024u);
    if (state.cached_display_list) fz_drop_display_list(ctx,state.cached_display_list);
  }
  fz_drop_document(ctx,doc); fz_drop_context(ctx);
}

static void TestNormalLandscapePageRetainsVisibleDetail(const char *path) {
  // At zoom 4x fit, the portrait viewport covers about 167 PDF units
  // vertically. These half-unit bands require about 333 visible transitions.
  // Rasterising the entire landscape page at fit scale loses those bands
  // before the viewport is enlarged to the 400-row screen.
  std::string bands = "0 g\n";
  for (int y = 0; y < 240; ++y)
    bands += "0 " + std::to_string(y) + " 400 0.5 re f\n";
  WritePdf(path, bands, 400, 240);
  fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT); assert(ctx);
  fz_register_document_handlers(ctx);
  fz_document *doc = fz_open_document(ctx, path); assert(doc);
  Book::MuPdfState state;
  state.ctx = ctx; state.doc = doc;
  state.page_width = 400; state.page_height = 240;
  state.document_kind = app_flow_utils::MuPdfDocumentKind::Pdf;
  state.target_top_width = 240; state.target_top_height = 400;
  state.viewport.zoom_index = 6;
  Text text;
  text.SetOrientation(0);
  assert(!text.IsWideTopScreenActive());
  assert(EnsureCurrentMuPdfInteractiveTile(&state, 0));
  const auto viewport = ComputeCurrentMuPdfViewport(&state);
  assert(BlitBitmapCacheViewport(&text, text.screenleft, 400, 240, 400,
                                state.current_interactive_tile, viewport, true));
  int transitions = 0;
  bool previous = false;
  for (int y = 0; y < 400; ++y) {
    const bool dark = ((text.screenleft[y * text.BufferStride() + 120] >> 11) & 31) < 16;
    if (y && dark != previous) ++transitions;
    previous = dark;
  }
  fprintf(stderr, "400px visible fine-band transitions: %d (minimum 250)\n", transitions);
  assert(transitions >= 250);
  if (state.cached_display_list) fz_drop_display_list(ctx, state.cached_display_list);
  fz_drop_document(ctx, doc); fz_drop_context(ctx);
}

static void TestInitialPageFitKeepsMarginsAndSquare(const char *path) {
  WritePdf(path, "1 0 0 rg 170 90 60 60 re f\n", 400, 240);
  fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT); assert(ctx);
  fz_register_document_handlers(ctx);
  fz_document *doc = fz_open_document(ctx, path); assert(doc);
  for (bool wide : {false, true}) {
    Text text;
    text.SetOrientation(0);
    text.SetScreen(text.screenleft);
    text.FillRect(0, 0, 240, 400, 0x07E0);
    assert(text.SetTopScreenWideMode(wide));
    Book::MuPdfState state;
    state.ctx = ctx; state.doc = doc;
    state.page_width = 400; state.page_height = 240;
    state.document_kind = app_flow_utils::MuPdfDocumentKind::Pdf;
    state.target_top_width = 240; state.target_top_height = 400;
    state.wide_top_screen = wide;
    state.viewport.zoom_index = pdf_view_utils::DefaultZoomIndex();
    const auto viewport = ComputeCurrentMuPdfViewport(&state);
    assert(viewport.left == 0 && viewport.top == 0);
    assert(viewport.width == 1 && viewport.height == 1);
    assert(EnsureCurrentMuPdfInteractiveTile(&state, 0));
    assert(BlitBitmapCacheViewport(&text, text.screenleft, 400, 240, 144,
                                  state.current_interactive_tile, viewport,
                                  true, 0, 128));
    int x0=240, x1=-1, y0=400, y1=-1;
    for (int y=0; y<400; ++y) {
      for (int x=0; x<240; ++x) {
        const u16 pixel=text.screenleft[y*text.BufferStride()+x];
        if (y<128 || y>=272) assert(pixel == 0x07E0);
        if (pixel == 0xF800) {
          x0=std::min(x0,x); x1=std::max(x1,x);
          y0=std::min(y0,y); y1=std::max(y1,y);
        }
      }
    }
    assert(x0==102 && x1==137 && y0==182 && y1==217);
    if (state.cached_display_list) fz_drop_display_list(ctx,state.cached_display_list);
  }
  fz_drop_document(ctx,doc); fz_drop_context(ctx);
}

struct ControlledAllocation {
  bool reject = false;
  size_t attempts = 0;
  size_t live = 0;
  size_t largest = 0, reject_at = (size_t)-1;
};
static void *ControlledMalloc(void *user, size_t size) {
  auto *control = static_cast<ControlledAllocation *>(user);
  ++control->attempts;
  control->largest = std::max(control->largest, size);
  void *result = control->reject || size >= control->reject_at ? nullptr : std::malloc(size);
  if (result) ++control->live;
  return result;
}
static void *ControlledRealloc(void *user, void *ptr, size_t size) {
  auto *control = static_cast<ControlledAllocation *>(user);
  ++control->attempts;
  control->largest = std::max(control->largest, size);
  if (control->reject || size >= control->reject_at) return nullptr;
  if (!size && ptr) { std::free(ptr); --control->live; return nullptr; }
  void *result = std::realloc(ptr,size);
  if (result && !ptr) ++control->live;
  return result;
}
static void ControlledFree(void *user, void *ptr) {
  if (ptr) --static_cast<ControlledAllocation *>(user)->live;
  std::free(ptr);
}
static void TestFitPreviewReusesFullPageRaster(const char *path) {
  WritePdf(path, "1 0 0 rg 170 90 60 60 re f\n", 400, 240);
  for (bool wide : {false, true}) for (int zoom : {2, 3, 4}) {
    ControlledAllocation control;
    fz_alloc_context allocator{&control,ControlledMalloc,ControlledRealloc,ControlledFree};
    fz_context *ctx = fz_new_context(&allocator, NULL, FZ_STORE_DEFAULT); assert(ctx);
    fz_register_document_handlers(ctx);
    fz_document *doc = fz_open_document(ctx, path); assert(doc);
    Book::MuPdfState state;
    state.ctx=ctx; state.doc=doc; state.page_width=400; state.page_height=240;
    state.document_kind=app_flow_utils::MuPdfDocumentKind::Pdf;
    state.viewport.zoom_index=zoom;
    state.wide_top_screen=wide;
    assert(EnsureCurrentMuPdfPreviewCache(&state, 0));
    assert(BitmapCacheValid(state.current_interactive_tile, 0));
    assert(state.current_interactive_tile.width == 1 &&
           state.current_interactive_tile.height == 1 &&
           "moderate zoom must prepare a complete bounded raster before panning");
    assert(state.current_interactive_tile.PixelCount() <= 1024u * 1024u);
    const u16 *tile=state.current_interactive_tile.PixelData();
    ResetBitmapCache(&state.current_preview);
    // Another MuPDF pixmap would exceed this threshold for this fixture.
    // Small page-object allocations remain permitted by the real allocator.
    control.largest=0; control.reject_at=16384;
    assert(EnsureCurrentMuPdfPreviewCache(&state, 0));
    assert(control.largest < control.reject_at);
    assert(state.current_interactive_tile.PixelData()==tile);
    state.viewport.interaction_active = true;
    state.viewport.center_x = 0.6f;
    assert(EnsureCurrentMuPdfInteractiveTile(&state, 0));
    assert(state.current_interactive_tile.PixelData() == tile);
    const auto &preview=state.current_preview;
    assert(preview.left==0 && preview.top==0 && preview.width==1 && preview.height==1);
    assert(preview.bitmap_width>0 && preview.bitmap_height>0);
    int x0=preview.bitmap_width, x1=-1, y0=preview.bitmap_height, y1=-1;
    for (int y=0; y<preview.bitmap_height; ++y) for (int x=0; x<preview.bitmap_width; ++x) {
      const u16 pixel=preview.PixelData()[y*preview.bitmap_width+x];
      if (x==0 || y==0 || x==preview.bitmap_width-1 || y==preview.bitmap_height-1)
        assert(pixel==0xffff);
      if (pixel==0xf800) {
        x0=std::min(x0,x); x1=std::max(x1,x);
        y0=std::min(y0,y); y1=std::max(y1,y);
      }
    }
    assert(x1>=x0 && y1>=y0 && std::abs((x1-x0)-(y1-y0))<=2);
    if (state.cached_display_list) fz_drop_display_list(ctx, state.cached_display_list);
    fz_drop_document(ctx, doc); fz_drop_context(ctx);
    assert(control.live==0);
  }
}
static void TestPanReusesBoundedRaster(const char *path) {
  WritePdf(path,"1 0 0 rg 170 270 60 60 re f\n",400,600);
  for (bool wide : {false,true}) for (int zoom : {3,6}) {
    ControlledAllocation control;
    fz_alloc_context allocator{&control,ControlledMalloc,ControlledRealloc,ControlledFree};
    fz_context *ctx=fz_new_context(&allocator,NULL,FZ_STORE_DEFAULT); assert(ctx);
    fz_register_document_handlers(ctx);
    fz_document *doc=fz_open_document(ctx,path); assert(doc);
    Book::MuPdfState state; state.ctx=ctx; state.doc=doc;
    state.page_width=400; state.page_height=600; state.wide_top_screen=wide;
    state.document_kind=app_flow_utils::MuPdfDocumentKind::Pdf;
    state.viewport.zoom_index=zoom; state.viewport.interaction_active=true;
    assert(EnsureCurrentMuPdfInteractiveTile(&state,0));
    const auto *pixels=state.current_interactive_tile.PixelData();
    assert(state.current_interactive_tile.PixelCount()<=1024u*1024u);
    const size_t attempts=control.attempts;
    control.reject=true;
    for (int frame=1; frame<=20; ++frame) {
      state.viewport.center_x=0.5f+frame*0.001f;
      state.viewport.center_y=0.5f+frame*0.001f;
      assert(EnsureCurrentMuPdfInteractiveTile(&state,0));
      assert(control.attempts==attempts && state.current_interactive_tile.PixelData()==pixels);
    }
    // Reusing a larger raster must still place page content at the current
    // viewport coordinates, rather than stretching the whole cached region.
    {
      Text text;
      text.SetOrientation(0);
      const auto viewport = ComputeCurrentMuPdfViewport(&state);
      assert(BlitBitmapCacheViewport(&text,text.screenleft,400,240,400,
          state.current_interactive_tile,viewport,true));
      int x0=240,x1=-1,y0=400,y1=-1;
      for (int y=0; y<400; ++y) for (int x=0; x<240; ++x) {
        if (text.screenleft[y*text.BufferStride()+x]==0xF800) {
          x0=std::min(x0,x); x1=std::max(x1,x);
          y0=std::min(y0,y); y1=std::max(y1,y);
        }
      }
      assert(x1>=x0 && y1>=y0);
      assert(std::fabs((x0+x1+1)*0.5f-(0.5f-viewport.left)/viewport.width*240)<2);
      assert(std::fabs((y0+y1+1)*0.5f-(0.5f-viewport.top)/viewport.height*400)<2);
    }
    if (zoom==6) {
      state.viewport.center_x=0.95f; state.viewport.center_y=0.95f;
      assert(!EnsureCurrentMuPdfInteractiveTile(&state,0));
      const size_t failed=control.attempts;
      assert(!EnsureCurrentMuPdfInteractiveTile(&state,0) && control.attempts==failed);
      control.reject=false;
      state.viewport.center_x=0.5f; state.viewport.center_y=0.5f;
      assert(EnsureCurrentMuPdfInteractiveTile(&state,0));
    }
    control.reject=false;
    // A larger bitmap is optional even at normal density. Failed reservation
    // must retry the original visible tile and keep the context usable.
    ResetBitmapCache(&state.current_interactive_tile);
    fz_drop_display_list(ctx,state.cached_display_list);
    state.cached_display_list=nullptr; state.cached_display_list_page=-1;
    state.viewport.center_x=state.viewport.center_y=0.5f;
    reject_native_pixels=true;
    assert(EnsureCurrentMuPdfInteractiveTile(&state,0));
    const auto viewport=ComputeCurrentMuPdfViewport(&state);
    assert(std::fabs(state.current_interactive_tile.width-viewport.width)<0.000001f);
    assert(std::fabs(state.current_interactive_tile.height-viewport.height)<0.000001f);
    assert(fz_caught(ctx)==FZ_ERROR_NONE);
    if(state.cached_display_list) fz_drop_display_list(ctx,state.cached_display_list);
    fz_drop_document(ctx,doc); fz_drop_context(ctx);
    assert(control.live==0);
  }
  puts("PASS: 20 consecutive pan frames reuse raster without MuPDF allocations; bounded fallback recovers");
}
static void TestFailedTileKeepsRequestIdentity(const char *path) {
  for (bool wide : {false, true}) {
    ControlledAllocation control;
    fz_alloc_context allocator{&control,ControlledMalloc,ControlledRealloc,ControlledFree};
    fz_context *ctx = fz_new_context(&allocator,NULL,FZ_STORE_DEFAULT); assert(ctx);
    fz_register_document_handlers(ctx);
    fz_document *doc = fz_open_document(ctx,path); assert(doc);
    Book::MuPdfState state; state.ctx=ctx; state.doc=doc;
    state.page_width=400; state.page_height=240; state.wide_top_screen=wide;
    state.document_kind=app_flow_utils::MuPdfDocumentKind::Pdf;
    state.viewport.zoom_index=6; state.viewport.center_x=0.25f;
    assert(EnsureCurrentMuPdfInteractiveTile(&state,0));
    state.viewport.center_x=0.75f; control.reject=true;
    assert(!EnsureCurrentMuPdfInteractiveTile(&state,0));
    auto &cache=state.current_interactive_tile;
    // Draw resets unmatched request keys. A failed tile must remain identified
    // while being invalid as a bitmap, or its failure guard is lost next frame.
    assert(cache.page == 0 && cache.zoom_index == 6);
    assert(!BitmapCacheValid(cache,0));
    size_t attempts=control.attempts;
    assert(!EnsureCurrentMuPdfInteractiveTile(&state,0));
    assert(control.attempts == attempts);
    control.reject=false; state.viewport.center_x=0.5f;
    assert(EnsureCurrentMuPdfInteractiveTile(&state,0));
    assert(BitmapCacheValid(cache,0));
    if(state.cached_display_list) fz_drop_display_list(ctx,state.cached_display_list);
    fz_drop_document(ctx,doc); fz_drop_context(ctx);
  }
}

static fz_document_load_page_fn *original_load_page = nullptr;
static int reused_page_loads = 0;
static fz_page *CountReusedPageLoads(fz_context *ctx, fz_document *doc,
                                    int chapter, int page) {
  ++reused_page_loads;
  return original_load_page(ctx, doc, chapter, page);
}

static void TestDisplayListRenderDoesNotReloadPage(const char *path) {
  WritePdf(path, "1 0 0 rg 170 270 60 60 re f\n", 400, 600);
  fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT); assert(ctx);
  fz_register_document_handlers(ctx);
  fz_document *doc = fz_open_document(ctx, path); assert(doc);
  fz_display_list *list = nullptr;
  RenderedMuPdfBitmap initial;
  assert(RenderMuPdfBitmap(ctx, doc, 0, 1, &initial, NULL, NULL,
                           NULL, NULL, &list));
  assert(list && initial.width == 400 && initial.height == 600);
  original_load_page = doc->load_page;
  doc->load_page = CountReusedPageLoads;
  reused_page_loads = 0;
  RenderedMuPdfBitmap reused;
  float width = 0, height = 0;
  const pdf_view_utils::NormalizedRect crop = {0.25f, 0.25f, 0.5f, 0.5f};
  assert(RenderMuPdfBitmap(ctx, doc, 0, 1, &reused, &width, &height,
                           &crop, list));
  assert(reused_page_loads == 0 && "a retained display list must not reload the PDF page");
  assert(width == 400 && height == 600 && reused.width == 200 && reused.height == 300);
  assert(reused.PixelData()[150 * 200 + 100] == 0xf800);
  assert(reused.PixelData()[0] == 0xffff);
  doc->load_page = original_load_page;
  fz_drop_display_list(ctx, list);
  fz_drop_document(ctx, doc); fz_drop_context(ctx);
}

static void TestNew3dsHighZoomPanRetainsSharpDetail(const char *path) {
  std::string bands="0 g\n";
  for(int y=0;y<600;++y)
    bands+="0 "+std::to_string(y)+" 400 0.5 re f\n";
  WritePdf(path,bands,400,600);
  for(bool wide : {false,true}) {
    ControlledAllocation control;
    fz_alloc_context allocator{&control,ControlledMalloc,ControlledRealloc,ControlledFree};
    fz_context *ctx=fz_new_context(&allocator,NULL,FZ_STORE_DEFAULT); assert(ctx);
    fz_register_document_handlers(ctx);
    fz_document *doc=fz_open_document(ctx,path); assert(doc);
    Book::MuPdfState state; state.ctx=ctx; state.doc=doc;
    state.page_width=400; state.page_height=600;
    state.document_kind=app_flow_utils::MuPdfDocumentKind::Pdf;
    state.is_new_3ds=true; state.wide_top_screen=wide;
    state.viewport.zoom_index=6;
    assert(EnsureCurrentMuPdfPreviewCache(&state,0));
    const auto *pixels=state.current_interactive_tile.PixelData();
    const size_t attempts=control.attempts;
    control.reject=true;
    Text text; text.SetOrientation(0);
    for(int frame=0;frame<30;++frame) {
      state.viewport.center_x=0.2f+0.6f*frame/29;
      state.viewport.center_y=0.8f-0.6f*frame/29;
      state.viewport.interaction_active=frame!=29;
      assert(EnsureCurrentMuPdfInteractiveTile(&state,0) &&
             "high zoom must reuse sharp page pixels during motion and release");
      const auto &cache=state.current_interactive_tile;
      assert(control.attempts==attempts && cache.PixelData()==pixels);
      assert(cache.PixelCount()<=4u*1024u*1024u);
      assert(cache.bitmap_width==960 && cache.bitmap_height==(wide?2880:1440));
      const auto viewport=ComputeCurrentMuPdfViewport(&state);
      assert(BlitBitmapCacheViewport(&text,text.screenleft,400,240,400,
                                     cache,viewport,true));
      int transitions=0; bool previous=false;
      for(int y=0;y<400;++y) {
        const bool dark=((text.screenleft[y*text.BufferStride()+120]>>11)&31)<16;
        if(y && dark!=previous) ++transitions;
        previous=dark;
      }
      assert(transitions>=200 && "pan frames must keep fine bands, not enlarge the overview");
    }
    control.reject=false;
    ResetBitmapCache(&state.current_interactive_tile);
    reject_native_pixels=true;
    assert(EnsureCurrentMuPdfInteractiveTile(&state,0));
    const auto &fallback=state.current_interactive_tile;
    assert(fallback.width<1 && fallback.height<1);
    assert(fallback.bitmap_width==240 && fallback.bitmap_height==(wide?800:400));
    assert(fz_caught(ctx)==FZ_ERROR_NONE);
    fz_drop_display_list(ctx,state.cached_display_list);
    fz_drop_document(ctx,doc); fz_drop_context(ctx);
    assert(control.live==0);
  }
}

static bool AcceptDecodedSamples(void *opaque, const raster_image::Rgb8View &s,
                                  float w, float h) {
  assert(s.Valid() && s.width == 240 && s.height == 800 && w == 240 && h == 400);
  for (int y = 0; y < 800; ++y)
    assert(s.Pixel(120, y) == (y & 1 ? 0 : 0xffff));
  return *static_cast<bool *>(opaque);
}
int main(int argc, char **argv) {
  assert(argc == 2);
  TestDisplayListRenderDoesNotReloadPage(argv[1]);
  TestNew3dsHighZoomPanRetainsSharpDetail(argv[1]);
  TestPanReusesBoundedRaster(argv[1]);
  TestNormalLandscapePageRetainsVisibleDetail(argv[1]);
  std::string stripes = "0 g\n";
  for (int y = 0; y < 400; ++y) stripes += "0 " + std::to_string(y) + " 240 0.5 re f\n";
  WritePdf(argv[1], stripes, 240, 400);
  fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT); assert(ctx);
  fz_register_document_handlers(ctx);
  fz_document *doc = fz_open_document(ctx, argv[1]); assert(doc);
  float width = 0, height = 0;
  RenderedMuPdfBitmap normal, native;
  assert(RenderMuPdfBitmap(ctx, doc, 0, 1, &normal, &width, &height));
  assert(normal.width == 240 && normal.height == 400 && width == 240 && height == 400);
  assert(RenderMuPdfBitmap(ctx, doc, 0, 1, &native, &width, &height,
      NULL, NULL, NULL, NULL, NULL, 1, 2));
  assert(native.width == 240 && native.height == 800 && native.native_pixels);
  for (int y = 0; y < 800; ++y)
    assert(native.PixelData()[y * 240 + 120] == (y & 1 ? 0 : 0xFFFF));
  bool accept = true;
  const raster_image::Rgb8Sink sink = {&accept, AcceptDecodedSamples};
  RenderedMuPdfBitmap direct;
  assert(RenderMuPdfBitmap(ctx, doc, 0, 1, &direct, &width, &height,
      NULL, NULL, NULL, NULL, NULL, 1, 2, false, 1024u * 1024u, &sink));
  assert(direct.width == 240 && direct.height == 800 && direct.PixelCount() == 0);
  accept = false;
  assert(RenderMuPdfBitmap(ctx, doc, 0, 1, &direct, &width, &height,
      NULL, NULL, NULL, NULL, NULL, 1, 2, false, 1024u * 1024u, &sink));
  assert(direct.PixelCount() == 240u * 800u);
  // Transfer ownership to the real cache without another allocation/copy.
  Book::MuPdfState::BitmapCache cache;
  const u16 *address = native.PixelData();
  StoreBitmapCache(&cache, 0, 0, 0, 0, 1, 1, &native);
  assert(cache.PixelData() == address && !native.native_pixels);
  assert(BitmapCacheValid(cache, 0) && cache.PixelCount() == 240u * 800u);
  ResetBitmapCache(&cache); assert(!BitmapCacheValid(cache, 0));
  assert(RenderMuPdfBitmap(ctx, doc, 0, 1, &native, &width, &height,
      NULL, NULL, NULL, NULL, NULL, 2, 1));
  assert(native.width == 480 && native.height == 400);
  RenderedMuPdfBitmap capped;
  assert(RenderMuPdfBitmap(ctx, doc, 0, 3, &capped, &width, &height,
      NULL, NULL, NULL, NULL, NULL, 1, 2));
  assert(capped.width == 720 && capped.height == 1200);
  // An optional allocation failure is handled, leaving the normal renderer
  // usable and the real MuPDF context clean enough for repeated teardown.
  reject_native_pixels = true;
  RenderedMuPdfBitmap failed;
  assert(!RenderMuPdfBitmap(ctx, doc, 0, 1, &failed, &width, &height,
      NULL, NULL, NULL, NULL, NULL, 1, 2));
  assert(failed.width == 0 && failed.PixelCount() == 0);
  assert(fz_caught(ctx) == FZ_ERROR_NONE);
  assert(RenderMuPdfBitmap(ctx, doc, 0, 1, &failed, &width, &height));
  assert(failed.width == 240 && failed.height == 400);
  fz_drop_document(ctx, doc); fz_drop_context(ctx);
  TestLandscapePageVisibleTile(argv[1]);
  TestFailedTileKeepsRequestIdentity(argv[1]);
  TestInitialPageFitKeepsMarginsAndSquare(argv[1]);
  TestFitPreviewReusesFullPageRaster(argv[1]);
  puts("PASS: real PDF native detail, bounded horizontal-page tiles, proportions, pan and allocation recovery");
}
