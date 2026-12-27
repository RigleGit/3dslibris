// Which tiles the zoomed PDF renders, in what order, which it frees and what it
// queues. mupdf_mosaic.cpp runs as built for the console; MuPDF and the GPU are
// fakes that write down what they are asked to do.
#include "formats/mupdf/mupdf_view.h"
#include "formats/mupdf/mupdf_raster_plan.h"

#include "formats/common/fixed_layout_viewport_utils.h"
#include "test_assert.h"

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

long long dslibris_test_clock = 0;
long long dslibris_test_clock_step = 0;

#include "mosaic_owners.inc"

namespace {
std::vector<std::string> events;
int textures_alive = 0, texture_limit = 1000;
bool fail_scratch = false, fail_list = false, fail_raster = false,
     fail_upload = false, list_fails_once = false;
int last_col = 0, last_row = 0, dropped_lists = 0;
struct Drawn {
  int col, row, epoch;
  float x, y, width, height;
};
std::vector<Drawn> drawn;
bool underlay_appended = false;
std::string underlay_source;
int epoch_seen = 0;

std::string Name(const char *verb, int col, int row) {
  return std::string(verb) + " " + std::to_string(col) + "," +
         std::to_string(row);
}
int Count(const char *verb) {
  int n = 0;
  for (const std::string &e : events)
    n += e.compare(0, std::string(verb).size(), verb) == 0;
  return n;
}
std::vector<std::string> Only(const char *verb) {
  std::vector<std::string> out;
  for (const std::string &e : events)
    if (e.compare(0, std::string(verb).size(), verb) == 0)
      out.push_back(e.substr(std::string(verb).size() + 1));
  return out;
}
} // namespace

// GPU fakes.
namespace fixed_layout_gpu {
struct TileTexture::Impl {
  int col, row;
  bool filled;
};
static char any_cache;

bool TileTexture::Create(Text *, int, int) {
  if (textures_alive >= texture_limit)
    return false;
  impl_ = new Impl{0, 0, false};
  ++textures_alive;
  return true;
}
void TileTexture::Reset() {
  if (!impl_)
    return;
  if (impl_->filled)
    events.push_back(Name("free", impl_->col, impl_->row));
  delete impl_;
  impl_ = nullptr;
  --textures_alive;
}
TileTexture::~TileTexture() { Reset(); }
TileTexture::TileTexture(TileTexture &&other) : impl_(other.impl_) {
  other.impl_ = nullptr;
}
TileTexture &TileTexture::operator=(TileTexture &&other) {
  if (this != &other) {
    Reset();
    impl_ = other.impl_;
    other.impl_ = nullptr;
  }
  return *this;
}
bool TileTexture::UploadHardware(const void *, int, int) { return false; }
bool TileTexture::UploadRgb8(const raster_image::Rgb8View &) {
  if (fail_upload)
    return false;
  impl_->col = last_col;
  impl_->row = last_row;
  impl_->filled = true;
  return true;
}
TextureCache::~TextureCache() {}
TextureCache::TextureCache(TextureCache &&o)
    : impl_(o.impl_), generation_(o.generation_), attempted_(o.attempted_) {}
TextureCache &TextureCache::operator=(TextureCache &&o) {
  impl_ = o.impl_;
  generation_ = o.generation_;
  return *this;
}
bool TextureCache::Upload(Text *, const uint16_t *pixels, size_t count, int,
                          int, int, uint64_t generation) {
  if (!pixels || !count)
    return false;
  impl_ = reinterpret_cast<Impl *>(&any_cache);
  generation_ = generation;
  return true;
}
void TextureCache::Reset() { impl_ = nullptr; }
void *AllocLinearScratch(size_t bytes) {
  return fail_scratch ? nullptr : std::malloc(bytes);
}
void FreeLinearScratch(void *p) { std::free(p); }
bool Queue(Text *, TextureCache &, const fixed_layout_tiles::Rect &source,
           const fixed_layout_tiles::Rect &, const fixed_layout_tiles::Rect &,
           int) {
  underlay_source = source.width == 1.0f && source.height == 1.0f ? "whole page"
                                                                  : "part";
  return true;
}
bool QueueTiles(Text *, const void *, const TileDraw *draws, size_t count,
                bool append) {
  drawn.clear();
  underlay_appended = append;
  for (size_t i = 0; i < count; ++i)
    drawn.push_back({draws[i].texture->impl_->col, draws[i].texture->impl_->row,
                     0, draws[i].x, draws[i].y, draws[i].width,
                     draws[i].height});
  return true;
}
} // namespace fixed_layout_gpu

// MuPDF fakes.
struct fz_display_list {};
static fz_display_list the_list;
fz_matrix fz_concat(fz_matrix a, fz_matrix) { return a; }
fz_matrix fz_scale(float x, float y) { return fz_make_matrix(x, 0, 0, y, 0, 0); }
fz_rect fz_rect_from_irect(fz_irect r) {
  return fz_make_rect(r.x0, r.y0, r.x1, r.y1);
}
fz_rect fz_bound_display_list(fz_context *, fz_display_list *) {
  return fz_make_rect(0, 0, 1, 1);
}
void fz_drop_display_list(fz_context *, fz_display_list *) { ++dropped_lists; }
fz_matrix MakeMuPdfRenderMatrix(fz_rect, float scale) {
  return fz_scale(scale, scale);
}
bool EnsureMuPdfDisplayListForPage(Book::MuPdfState *s, int page,
                                   fz_display_list **out) {
  *out = s->cached_display_list_page == page ? s->cached_display_list : NULL;
  return true;
}
bool BuildMuPdfDisplayList(fz_context *, fz_document *, int,
                           fz_display_list **out, fz_rect *) {
  const bool fail = fail_list || list_fails_once;
  list_fails_once = false;
  events.push_back(fail ? "list failed" : "list");
  *out = fail ? NULL : &the_list;
  return !fail;
}
size_t LastMuPdfDisplayListBytes() { return 100; }
bool RenderMuPdfTileToBuffer(fz_context *, fz_display_list *, fz_matrix,
                             fz_irect bbox, bool, unsigned char *) {
  last_col = (bbox.x0 + 1) / fixed_layout_mosaic::kInterior;
  last_row = (bbox.y0 + 1) / fixed_layout_mosaic::kInterior;
  if (fail_raster)
    return false;
  events.push_back(Name("render", last_col, last_row));
  return true;
}

namespace {
struct View {
  Book::MuPdfState state;
  alignas(8) char text_storage[8];
  int page = 0;

  // A 600x900 page on a 240x400 screen at 4x: 960x1440 pixels, 4x6 tiles.
  View() {
    events.clear();
    drawn.clear();
    underlay_source.clear();
    texture_limit = 1000;
    fail_scratch = fail_list = fail_raster = fail_upload = list_fails_once =
        false;
    dslibris_test_clock_step = 0;
    state.ctx = reinterpret_cast<fz_context *>(1);
    state.doc = reinterpret_cast<fz_document *>(1);
    state.page_width = 600;
    state.page_height = 900;
    state.viewport.max_zoom_index = 6;
    state.viewport.zoom_index = 6;
    state.viewport.center_x = state.viewport.center_y = 0;
  }
  pdf_view_utils::NormalizedRect Viewport() const {
    return pdf_view_utils::ComputeViewportRect(
        state.page_width, state.page_height,
        pdf_view_utils::ZoomForIndex(state.viewport.zoom_index),
        state.target_top_width, state.target_top_height,
        state.viewport.center_x, state.viewport.center_y);
  }
  bool Draw() {
    events.clear();
    drawn.clear();
    underlay_source.clear();
    const pdf_view_utils::PreviewLayout top = {0, 0, state.target_top_width,
                                               state.target_top_height};
    return DrawMuPdfMosaic(&state, reinterpret_cast<Text *>(text_storage), page,
                           Viewport(), top);
  }
  void Idle() {
    state.mosaic.idle_go = true;
    Draw();
  }
  void Settle() {
    Draw();
    for (int i = 0; i < 100 && state.mosaic.pending; ++i)
      Idle();
  }
  void Center(float x, float y) {
    state.viewport.center_x = x;
    state.viewport.center_y = y;
  }
};

typedef std::vector<std::string> List;

void TestWhenTilesApply() {
  View v;
  test::ExpectTrue("4x zoom uses tiles", UseMuPdfMosaic(&v.state));
  v.state.viewport.zoom_index = 4;
  test::ExpectTrue("2x does not", !UseMuPdfMosaic(&v.state));
  v.state.viewport.zoom_index = 2;
  test::ExpectTrue("page fit does not", !UseMuPdfMosaic(&v.state));
  v.state.viewport.zoom_index = 6;
  v.state.is_new_3ds = true;
  test::ExpectTrue("New 3DS keeps a page that fits its raster budget whole",
                   !UseMuPdfMosaic(&v.state));
  v.state.page_width = 900;
  v.state.page_height = 900;
  v.state.target_top_width = 400;
  v.state.target_top_height = 240;
  v.state.wide_top_screen = true;
  test::ExpectTrue("still whole at 1.8M samples", !UseMuPdfMosaic(&v.state));
  v.state.is_new_3ds = false;
  test::ExpectTrue("Old 3DS tiles it", UseMuPdfMosaic(&v.state));
  v.state.page_width = v.state.page_height = 0;
  test::ExpectTrue("no page, no grid", !UseMuPdfMosaic(&v.state));
  View gpu;
  gpu.state.draw.GpuFailed();
  test::ExpectTrue("not after a GPU failure", !UseMuPdfMosaic(&gpu.state));
  View failed;
  failed.state.mosaic.failed = true;
  test::ExpectTrue("not after a tile failure", !UseMuPdfMosaic(&failed.state));
}

void TestFirstDrawAndIdleMargin() {
  View v;
  test::ExpectTrue("drawn", v.Draw());
  test::ExpectTrue("visible tiles nearest the view centre first",
                   Only("render") == List({"0,0", "0,1"}));
  test::ExpectEq("one display list", Count("list"), 1);
  test::ExpectTrue("both drawn", drawn.size() == 2);
  test::ExpectTrue("margin tiles are still owed", v.state.mosaic.pending &&
                                                      !v.state.mosaic.visible_pending);
  test::ExpectTrue("so the pump keeps drawing", MuPdfMosaicWantsIdleWork(&v.state));
  test::ExpectTrue("a plain redraw renders nothing",
                   v.Draw() && Count("render") == 0 && drawn.size() == 2);
  v.Idle();
  test::ExpectTrue("idle renders the ring, nearest first",
                   Only("render") == List({"1,0", "1,1", "0,2", "1,2"}));
  test::ExpectTrue("then nothing is owed", !v.state.mosaic.pending &&
                                               !MuPdfMosaicWantsIdleWork(&v.state));
}

void TestPassBudget() {
  View v;
  dslibris_test_clock_step = 25;
  v.Draw();
  test::ExpectTrue("one tile per pass when time runs out",
                   Only("render") == List({"0,0"}));
  test::ExpectTrue("visible work left",
                   v.state.mosaic.pending && v.state.mosaic.visible_pending);
  v.Draw();
  test::ExpectTrue("the next pass takes the next one",
                   Only("render") == List({"0,1"}));
}

void TestPanning() {
  View v;
  v.Settle();
  v.Center(1, 0); // right edge
  v.Draw();
  test::ExpectTrue("pan right renders only the new columns",
                   Only("render") == List({"3,0", "3,1", "2,0", "2,1"}));
  test::ExpectEq("nothing is freed within budget", Count("free"), 0);
  v.Settle();
  v.Center(1, 1);
  v.Draw();
  test::ExpectTrue("pan down renders the lower rows",
                   Only("render") == List({"3,4", "3,5", "2,4", "2,5"}));
  v.Settle();
  v.Center(0, 1);
  v.Draw();
  test::ExpectTrue("pan left renders what is not cached yet",
                   Only("render") == List({"0,4", "0,5"}));
  v.Settle();
  v.Center(0, 0);
  v.Draw();
  test::ExpectTrue("panning back up renders nothing: still cached",
                   Count("render") == 0 && drawn.size() == 2);
}

void TestPageChange() {
  View v;
  v.Settle();
  const int tiles = (int)v.state.mosaic.tiles.size();
  v.page = 1;
  v.Draw();
  test::ExpectEq("every tile of the old page is freed", Count("free"), tiles);
  test::ExpectTrue("and the new page starts over",
                   Only("render") == List({"0,0", "0,1"}));
}

// 900x900 page, wide portrait screen: two samples down, 4x12 tiles of 128 KiB
// against the 28 an Old 3DS keeps.
void TestMemoryLimit() {
  View v;
  v.state.page_width = 900;
  v.state.page_height = 900;
  v.state.wide_top_screen = true;
  bool freed = false;
  for (int step = 0; step <= 10; ++step) {
    v.Center(step % 2 ? 1.0f : 0.0f, step / 10.0f);
    v.Draw();
    freed |= Count("free") > 0;
    test::ExpectTrue("never over the budget",
                     v.state.mosaic.bytes <= 3584u * 1024u);
    v.Idle();
    freed |= Count("free") > 0;
    test::ExpectTrue("never over the budget when idle",
                     v.state.mosaic.bytes <= 3584u * 1024u);
  }
  test::ExpectTrue("old tiles made room", freed);
  test::ExpectTrue("still working", !v.state.mosaic.failed);
}

void TestTextureShortage() {
  View v;
  v.Settle();
  texture_limit = textures_alive;
  v.Center(1, 1);
  test::ExpectTrue("drawn with tiles taken from the old view", v.Draw());
  test::ExpectTrue("freed to render", Count("free") > 0 && Count("render") > 0);
  View none;
  texture_limit = textures_alive;
  test::ExpectTrue("no texture at all gives up", !none.Draw());
  test::ExpectTrue("for the session", none.state.mosaic.failed);
}

void TestFailures() {
  View scratch;
  fail_scratch = true;
  test::ExpectTrue("no scratch memory", !scratch.Draw() &&
                                            scratch.state.mosaic.failed);
  View raster;
  fail_raster = true;
  test::ExpectTrue("cancelled render", !raster.Draw() &&
                                           raster.state.mosaic.failed &&
                                           raster.state.mosaic.tiles.empty());
  test::ExpectEq("its texture is returned", textures_alive, 0);
  View upload;
  fail_upload = true;
  test::ExpectTrue("failed upload", !upload.Draw() && upload.state.mosaic.failed);
  View list;
  fail_list = true;
  test::ExpectTrue("no display list", !list.Draw() && list.state.mosaic.failed);
  View retry;
  fz_display_list kept;
  retry.state.kept_display_list = &kept;
  retry.state.kept_display_list_page = 3;
  list_fails_once = true;
  dropped_lists = 0;
  test::ExpectTrue("the kept list is given up for a second try", retry.Draw());
  test::ExpectTrue("once", dropped_lists == 1 && !retry.state.kept_display_list);
}

void TestZoomKeepsOldTilesUntilIdle() {
  View v;
  v.state.viewport.zoom_index = 5;
  v.Settle();
  const int old_tiles = (int)v.state.mosaic.tiles.size();
  v.state.viewport.zoom_index = 6;
  v.state.draw.ZoomChanged(true);
  test::ExpectTrue("old tiles stand in", v.Draw() && Count("render") == 0 &&
                                             !drawn.empty());
  test::ExpectTrue("still waiting", v.state.draw.SharpWaitsForIdle());
  test::ExpectTrue("released when idle", v.state.draw.ReleaseSharp());
  dslibris_test_clock_step = 25;
  v.Draw();
  test::ExpectTrue("first sharp tile over the old ones",
                   Count("render") == 1 && drawn.size() > 1 &&
                       drawn.back().col == 0 && drawn.back().row == 0);
  dslibris_test_clock_step = 0;
  v.Draw();
  test::ExpectEq("old tiles freed once the view is sharp", Count("free"),
                 old_tiles);
  test::ExpectTrue("done waiting", !v.state.draw.SharpWaitsForIdle());
}

void TestUnderlay() {
  View v;
  dslibris_test_clock_step = 25;
  v.state.current_preview.page = 0;
  v.state.current_preview.bitmap_width = 2;
  v.state.current_preview.bitmap_height = 2;
  v.state.current_preview.pixels.assign(4, 0);
  v.Draw();
  test::ExpectTrue("overview under the missing tiles",
                   underlay_source == "whole page" && underlay_appended);
  v.Draw();
  test::ExpectTrue("not under a complete view",
                   underlay_source.empty() && !underlay_appended);

  View classic;
  dslibris_test_clock_step = 25;
  Book::MuPdfState::BitmapCache &tile = classic.state.current_interactive_tile;
  tile.page = 0;
  tile.bitmap_width = 2;
  tile.bitmap_height = 2;
  tile.pixels.assign(4, 0);
  tile.width = tile.height = 0.5f;
  classic.Draw();
  test::ExpectTrue("the classic raster stands in first",
                   underlay_source == "part");
  classic.Draw();
  test::ExpectTrue("and is dropped once the view is sharp",
                   classic.state.current_interactive_tile.page == -1);
}

void TestScreenShapes() {
  View wide;
  wide.state.wide_top_screen = true;
  wide.Draw();
  test::ExpectTrue("wide samples twice along the 400 px axis",
                   wide.state.mosaic.dx == 1 && wide.state.mosaic.dy == 2);
  const int tiles = (int)wide.state.mosaic.tiles.size();
  wide.state.wide_top_screen = false;
  wide.Draw();
  test::ExpectEq("leaving wide drops the dense tiles", Count("free"), tiles);

  View landscape;
  landscape.state.target_top_width = 400;
  landscape.state.target_top_height = 240;
  landscape.state.wide_top_screen = true;
  landscape.Draw();
  test::ExpectTrue("landscape is dense across",
                   landscape.state.mosaic.dx == 2 &&
                       landscape.state.mosaic.dy == 1);
}
} // namespace

int main() {
  TestWhenTilesApply();
  TestFirstDrawAndIdleMargin();
  TestPassBudget();
  TestPanning();
  TestPageChange();
  TestMemoryLimit();
  TestTextureShortage();
  TestFailures();
  TestZoomKeepsOldTilesUntilIdle();
  TestUnderlay();
  TestScreenShapes();
  puts("PASS: zoomed PDF tile choice, order, reuse and fallbacks");
}
