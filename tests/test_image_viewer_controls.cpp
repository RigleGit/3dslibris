#include "reader/reader_layout_state.h"
#include "reader/image_viewer_session.h"
#include "reader/image_view_utils.h"
#include "reader/image_viewer_formats.h"
#include "app/frame_input.h"
#include "app/screen_idle_controller.h"
#include "app/app_mode.h"
#include "formats/common/fixed_layout_screen_constants.h"
#include "shared/orientation_utils.h"
#include "reader/reader_control_scheme.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

enum {
  KEY_A = 1,
  KEY_B = 2,
  KEY_X = 4,
  KEY_Y = 8,
  KEY_START = 16,
  KEY_SELECT = 32,
  KEY_DLEFT = 64,
  KEY_DRIGHT = 128,
  KEY_DUP = 256,
  KEY_DDOWN = 512,
  KEY_TOUCH = 1024, KEY_L = 2048, KEY_R = 4096
};
struct circlePosition {
  int dx = 0, dy = 0;
};
void hidCircleRead(circlePosition *p) {
  *p = circlePosition();
}
#define DBG_LOGF(...) ((void)0)
struct Skin {
  int x, y, w, h;
  UiButtonSkinState state;
};
static std::vector<Skin> skins;
bool UiButtonSkin_Init() {
  return true;
}
UiButtonIconId UiButtonSkin_IconFromLabel(const char *) {
  return UI_BUTTON_ICON_NONE;
}
int UiButtonSkin_IconBlockWidth(int) {
  return 0;
}
void UiButtonSkin_Draw(u16 *, int, int, int, int x, int y, int w, int h,
                       UiButtonSkinState state, bool) {
  skins.push_back({x, y, w, h, state});
}
void UiButtonSkin_DrawIcon(u16 *, int, int, int, int, int, int, int,
                           UiButtonIconId, bool) {}
static unsigned viewer_decodes = 0, viewer_reads = 0;
static bool viewer_decode_ok = true;
namespace raster_image {
bool Bitmap::Allocate(int w, int h) {
  pixels.reset(new u16[(size_t)w*h]()); width=w; height=h; return true;
}
bool Decode(const unsigned char *, size_t, int w, int h, u16, Bitmap *out, const char **error) {
  ++viewer_decodes;
  if (!viewer_decode_ok) { if (error) *error = "Decode failed"; return false; }
  out->Allocate(w,h); out->original_width=out->original_height=1000;
  if (error) *error=nullptr;
  return true;
}
void FreePixels::operator()(uint16_t *p) const {
  delete[] p;
}
} // namespace raster_image
static std::vector<bool> qualities;
static size_t bottom_blit_pixels = 0;
unsigned viewer_gpu_upload_attempts = 0, viewer_gpu_resets = 0;
bool viewer_gpu_available = false, viewer_gpu_queue_ok = true;
fixed_layout_tiles::Rect viewer_gpu_viewport;
namespace fixed_layout_blit_utils {
void BlitRgb565BitmapScaledCrop(Text *text, u16 *screen, int, int, int, int w, int h,
                                const u16 *, size_t, int, int, int, int, int,
                                int, bool quality, int) {
  qualities.push_back(quality);
  if (screen == text->screenbottom) bottom_blit_pixels += (size_t)w*h;
}
} // namespace fixed_layout_blit_utils
struct Page {
  enum { IMAGE };
  struct Item {
    int kind;
    unsigned token_offset;
    u16 image_id;
  };
  std::vector<Item> items{{IMAGE, 0, 1}};
  const std::vector<Item> &GetRenderedSelectables() const {
    return items;
  }
};
struct InlineImageMetadata { int width=0, height=0; };
struct Book {
  bool ReadInlineImageSource(u16, image_memory::Bytes *source) {
    ++viewer_reads; return source->resize(16);
  }
  bool GetInlineImageMetadata(u16, InlineImageMetadata *) { return false; }
  Page page;
  const char *name = "book.epub";
  const char *GetFileName() {
    return name;
  }
  bool IsMobiFile() {
    return false;
  }
  unsigned GetPageCount() {
    return 1;
  }
  int GetPosition() {
    return 0;
  }
  Page *GetPage() {
    return &page;
  }
  int GetFocusedInlineLinkIndex() {
    return 0;
  }
  unsigned GetOpenSessionId() {
    return 1;
  }
  unsigned GetLayoutRevision() {
    return 1;
  }
};
struct Prefs {
  int control_scheme_portrait = 0, control_scheme_landscape = 0;
};
struct App {
  Book book;
  std::unique_ptr<Text> ts{new Text};
  std::unique_ptr<Prefs> prefs{new Prefs};
  struct Keys {
    u32 a = KEY_A, b = KEY_B, x = KEY_X, y = KEY_Y, start = KEY_START,
        select = KEY_SELECT, l = KEY_L, r = KEY_R, zl = 0, zr = 0,
        dup = KEY_DUP, ddown = KEY_DDOWN, dleft = KEY_DLEFT,
        dright = KEY_DRIGHT, up = 0, down = 0, left = 0, right = 0;
  } key;
  reader::ReaderLayoutState reader_layout;
  AppMode mode = AppMode::Book;
  bool abort = false;
  Book *GetCurrentBook() {
    return &book;
  }
  bool ShouldAbortWork() {
    return abort;
  }
  bool BookNeedsRelayout(Book *) {
    return false;
  }
  void ApplyRenderOrientation(unsigned char value) {
    ts->orientation = value;
    ts->landscape = value == 2;
  }
  bool PresentIfDirty() { return true; }
  void ResetPageRepeat() {}
  void SetMode(AppMode value) {
    mode = value;
  }
  void PrintStatus(const char *) {}
  void ShowLibraryView() {
    mode = AppMode::Browser;
  }
  void ShowSettingsView(bool) {
    mode = AppMode::Prefs;
  }
};
struct ReaderController {
  App &app_;
  std::unique_ptr<ReaderImageViewerSession> image_viewer_;
  explicit ReaderController(App &app) : app_(app) {}
  bool ImageViewerValid() const {
    return image_viewer_ != nullptr;
  }
  void InvalidateSearch(bool) {}
  void InvalidateImageViewer() {
    image_viewer_.reset();
  }
  void CloseImageViewer() {
    image_viewer_.reset();
    app_.mode = AppMode::Book;
  }
  bool LoadImageViewer(int zoom);
  bool RestoreImageViewerBitmap(bool refresh = false);
  void OpenImageViewer();
  void DrawImageViewer();
  void RunImageViewerFrame(const FrameInput &);
  void SuspendImageViewer();
};
#include "shared/book_ext_utils.h"
#include "ui/scoped_text_state.h"
#include "image_viewer_under_test.inc"

struct Fixture {
  App app;
  ReaderController reader{app};
  explicit Fixture(unsigned char orientation,int width=1000,int height=1000) {
    app.reader_layout.orientation = orientation;
    reader.OpenImageViewer();
    auto &s = *reader.image_viewer_;
    s.loading = s.wait_release = false;
    s.image.width=s.image.original_width=width;
    s.image.height=s.image.original_height=height;
    s.image.pixels.reset(new u16[(size_t)width*height]());
    Draw();
  }
  void Draw() {
    skins.clear();
    app.ts->printed.clear();
    qualities.clear();
    // This helper requests a fresh control-layout capture. Input frames below
    // retain the actual cached panel and exercise its invalidation separately.
    reader.image_viewer_->panel_dirty = true;
    reader.DrawImageViewer();
  }
  void Input(u32 down, u32 held = 0, int x = 0, int y = 0) {
    // Independent inverse mapping from logical touch coordinates to raw panel.
    int rx = x, ry = y;
    if (app.reader_layout.orientation == 0) {
      rx = 319 - y;
      ry = x;
    } else if (app.reader_layout.orientation == 1) {
      rx = y;
      ry = 239 - x;
    }
    if(reader.image_viewer_ && reader.image_viewer_->preview_viewport_valid)
      app.ts->screenbottom_cache_generation=reader.image_viewer_->preview_expected_generation;
    reader.RunImageViewerFrame(
        FrameInput(down, held, (held & KEY_TOUCH) != 0, rx, ry, 0));
  }
  Skin Control(const char *label) {
    for (const auto &p : app.ts->printed)
      if (p.text == label)
        for (const auto &b : skins)
          if (p.x > b.x && p.x < b.x + b.w && p.y > b.y && p.y <= b.y + b.h)
            return b;
    fprintf(stderr, "Missing clickable control: %s\n", label);
    assert(false);
    return {};
  }
  void Tap(const Skin &b) {
    Input(KEY_TOUCH, KEY_TOUCH, b.x + b.w / 2, b.y + b.h / 2);
  }
};
// Every format whose pictures the book can hand over opens them.
void TestFormats() {
  for (const char *name : {"a.epub", "a.fb2", "a.fbz", "a.docx", "a.docm",
                           "a.dotx", "a.DOTM", "a.odt", "a.txt"}) {
    App app;
    ReaderController reader{app};
    app.book.name = name;
    reader.OpenImageViewer();
    const bool want = !strstr(name, ".odt") && !strstr(name, ".txt");
    if ((app.mode == AppMode::ImageViewer) != want) {
      fprintf(stderr, "%s: viewer %s\n", name, want ? "did not open" : "opened");
      assert(false);
    }
  }
}
void TestLayout() {
  for (unsigned char orientation : {0, 1, 2}) {
    Fixture f(orientation);
    for (int mode : {0, 1, 2}) {
      auto &s = *f.reader.image_viewer_;
      if (mode == 1)
        s.message = std::string(300, 'W');
      if (mode == 2) {
        s.image = raster_image::Bitmap();
        s.message = "Image unavailable (resource/memory limit)";
      }
      f.Draw();
      const int width = orientation == 2 ? 320 : 240,
                height = orientation == 2 ? 240 : 320;
      assert(skins.size() == 8);
      for (const char *label :
           {"zoom+", "zoom-", "fit", "back", "lib", "prefs", "rot <", "rot >"})
        f.Control(label);
      for (const char *key :
           {"(A)", "(B)", "(X)", "(Y)", "(ST)", "(SEL)", "(L)", "(R)"}) {
        bool found = false;
        for (const auto &p : f.app.ts->printed)
          found |= p.text == key;
        assert(found);
      }
      for (const auto &b : skins) {
        assert(b.x >= 0 && b.y >= 0 && b.x + b.w <= width &&
               b.y + b.h <= height);
        if (mode != 2)
          assert(s.overview.y + s.overview.height < b.y);
      }
      for (const auto &p : f.app.ts->printed) {
        assert(p.screen == f.app.ts->screenbottom);
        for (const auto &b : skins) {
          if (p.x > b.x && p.x < b.x + b.w && p.y > b.y && p.y <= b.y + b.h) {
            // Leave 6px below glyphs, including the 2px descenders/parens,
            // so the shortcut clears the rounded button border.
            assert(p.y + 2 <= b.y + b.h - 6);
            assert(p.x + (int)p.text.size() * 7 <= b.x + b.w);
          }
        }
        assert(p.x >= 0 && p.x + (int)p.text.size() * 7 <= width &&
               p.y <= height);
      }
      assert(f.app.ts->GetPixelSize() == 14 && f.app.ts->margin.bottom == 36 &&
             f.app.ts->wrap);
    }
  }
}
void TestActions() {
  for (unsigned char orientation : {0, 1, 2}) {
    for (bool touch : {false, true}) {
      Fixture f(orientation);
      auto &s = *f.reader.image_viewer_;
      auto action = [&](const char *label, u32 key) {
        f.Draw();
        if (touch)
          f.Tap(f.Control(label));
        else
          f.Input(key, key);
        f.Input(0);
      };
      action("zoom+", KEY_A);
      assert(s.viewport.zoom_index == 3);
      assert(s.viewport.center_x == 0.5f && s.viewport.center_y == 0.5f);
      action("zoom-", KEY_B);
      assert(s.viewport.zoom_index == 2);
      s.viewport.zoom_index = 4;
      s.viewport.center_x = 0.8f;
      action("fit", KEY_X);
      assert(s.viewport.zoom_index == 2 && s.viewport.center_x == 0.5f);
      for (int i = 0; i < 8; ++i)
        action("zoom+", KEY_A);
      assert(s.viewport.zoom_index == 6);
      for (int i = 0; i < 8; ++i)
        action("zoom-", KEY_B);
      assert(s.viewport.zoom_index == 2);
      action("back", KEY_Y);
      assert(f.app.mode == AppMode::Book && !f.reader.image_viewer_);
      for (const auto &target : std::vector<std::pair<const char *, u32>>{
               {"lib", KEY_START}, {"prefs", KEY_SELECT}}) {
        Fixture other(orientation);
        if (touch)
          other.Tap(other.Control(target.first));
        else
          other.Input(target.second, target.second);
        assert(other.app.mode == (target.second == KEY_START ? AppMode::Browser
                                                             : AppMode::Prefs));
        assert(!other.reader.image_viewer_);
      }
    }
  }
}
void TestUnavailableControls() {
  for (unsigned char orientation : {0, 1, 2}) {
    for (const char *destination : {"back", "lib", "prefs"}) {
      Fixture f(orientation);
      auto &s = *f.reader.image_viewer_;
      s.image = raster_image::Bitmap();
      s.message = "Image unavailable";
      f.Draw();
      for (const char *label : {"zoom+", "zoom-", "fit"}) {
        const Skin b = f.Control(label);
        assert(b.state == UI_BUTTON_STATE_DISABLED);
        f.Tap(b);
        f.Input(0);
        assert(s.viewport.zoom_index == 2 && !s.viewport.interaction_active);
      }
      f.Tap(f.Control(destination));
      assert(!f.reader.image_viewer_);
      assert(f.app.mode == (strcmp(destination, "back") == 0 ? AppMode::Book
                            : strcmp(destination, "lib") == 0
                                ? AppMode::Browser
                                : AppMode::Prefs));
    }
  }
}
void TestTouchOwnership() {
  for (unsigned char orientation : {0, 1, 2}) {
    Fixture f(orientation);
    auto &s = *f.reader.image_viewer_;
    s.viewport.zoom_index = 4;
    f.Draw();
    f.Input(KEY_TOUCH, KEY_TOUCH, 0, 0);
    assert(s.viewport.center_x == 0.5f && s.viewport.center_y == 0.5f &&
           !s.viewport.interaction_active);
    const int x = s.overview.x + 5, y = s.overview.y + 5;
    f.Input(0, KEY_TOUCH, x,
            y); // A gesture started outside the preview cannot become a pan.
    assert(s.viewport.center_x == 0.5f && s.viewport.center_y == 0.5f);
    f.Input(0);
    f.Input(KEY_TOUCH, KEY_TOUCH, x, y);
    assert(s.viewport.center_x < 0.5f && s.viewport.center_y < 0.5f &&
           s.viewport.interaction_active);
    qualities.clear();
    f.Input(0);
    assert(!s.viewport.interaction_active && !qualities.empty() &&
           qualities.front());
    f.Input(KEY_DRIGHT, KEY_DRIGHT);
    qualities.clear();
    f.Input(0);
    assert(!s.viewport.interaction_active && !qualities.empty() &&
           qualities.front());
    f.Input(KEY_TOUCH, KEY_TOUCH, x, y);
    f.reader.SuspendImageViewer();
    s.image.width = s.image.height = s.image.original_width =
        s.image.original_height = 1000;
    s.image.pixels.reset(new u16[1000 * 1000]());
    s.loading = s.suspended = false;
    f.Input(0); // Release gate after HOME.
    s.viewport.center_x = s.viewport.center_y = 0.5f;
    f.Input(0, KEY_TOUCH, x, y); // A stale gesture must not be resumed.
    assert(s.viewport.center_x == 0.5f && s.viewport.center_y == 0.5f);
  }
}
void TestPanRetainsControlsUntilStatusChanges() {
  for (unsigned char orientation : {0, 1, 2}) {
    Fixture f(orientation);
    auto &s = *f.reader.image_viewer_;
    s.viewport.zoom_index = 4;
    f.Draw();
    skins.clear();
    f.app.ts->printed.clear();
    qualities.clear();
    f.Input(KEY_DRIGHT, KEY_DRIGHT);
    assert(!qualities.empty() && !qualities.front());
    assert(skins.empty() && f.app.ts->printed.empty());
    f.Input(0);
    assert(skins.empty() && f.app.ts->printed.empty());
    s.message = "Image load failed";
    f.Input(KEY_DLEFT, KEY_DLEFT);
    assert(skins.size() == 8);
    bool showed_error = false;
    for (const auto &p : f.app.ts->printed)
      showed_error |= p.text == "Image load failed";
    assert(showed_error);
  }
}
static void TestGpuOnlyViewer() {
  viewer_gpu_available = viewer_gpu_queue_ok = viewer_decode_ok = true;
  {
    Fixture f(0);
    auto &s = *f.reader.image_viewer_;
    s.viewport.zoom_index = 4;
    s.preview.Allocate(s.overview.width, s.overview.height);
    s.preview_ready = true;
    f.Draw();
    assert(!s.image.pixels && s.gpu.Matches(s.image_generation));
    const unsigned uploads = viewer_gpu_upload_attempts;
    viewer_decodes = viewer_reads = 0;
    f.Input(KEY_DRIGHT, KEY_DRIGHT);
    f.Input(KEY_B, KEY_B);
    assert(s.viewport.zoom_index == 3 && s.viewport.interaction_active == false);
    assert(!s.image.pixels && viewer_decodes == 0 && viewer_reads == 0);
    assert(viewer_gpu_upload_attempts == uploads);
    // Failure to decode a larger source must preserve the usable GPU image.
    viewer_decode_ok = false;
    assert(!f.reader.LoadImageViewer(5));
    assert(s.gpu.Matches(s.image_generation) && !s.image.pixels);
    viewer_decode_ok = true;
    // A rejected queue reconstructs once, then stays on CPU during panning.
    viewer_gpu_queue_ok = false;
    viewer_decodes = 0;
    f.Input(KEY_DLEFT, KEY_DLEFT);
    assert(s.image.pixels && viewer_decodes == 1);
    f.Input(KEY_DRIGHT, KEY_DRIGHT);
    assert(s.image.pixels && viewer_decodes == 1);
  }
  viewer_gpu_queue_ok = true;
  {
    Fixture f(0);
    auto &s = *f.reader.image_viewer_;
    s.preview.Allocate(s.overview.width, s.overview.height);
    s.preview_ready = true;
    f.Draw();
    assert(!s.image.pixels);
    viewer_gpu_queue_ok = viewer_decode_ok = false;
    viewer_decodes = 0;
    f.Input(KEY_DRIGHT, KEY_DRIGHT);
    f.Input(KEY_DLEFT, KEY_DLEFT);
    assert(viewer_decodes == 1 && !s.image.pixels);
    assert(f.app.mode == AppMode::ImageViewer);
    f.Input(KEY_Y, KEY_Y);
    assert(f.app.mode == AppMode::Book);
  }
  viewer_gpu_queue_ok = viewer_decode_ok = true;
  {
    Fixture f(0);
    const unsigned resets = viewer_gpu_resets;
    f.reader.SuspendImageViewer();
    assert(viewer_gpu_resets == resets && "APT hook defers GPU destruction");
    f.reader.DrawImageViewer();
    assert(viewer_gpu_resets == resets + 1);
  }
  viewer_gpu_available = false;
}
void TestRotation() {
  for(unsigned char orientation:{0,1,2}) for(bool touch:{false,true}) {
    Fixture f(orientation);auto &s=*f.reader.image_viewer_;
    s.viewport.zoom_index=6;s.viewport.center_x=.4f;s.viewport.center_y=.6f;
    viewer_decodes=0;
    for(int turn=1;turn<=4;++turn) {
      if(touch) f.Tap(f.Control("rot >"));else f.Input(KEY_R,KEY_R);
      f.Input(0);f.Draw();
      assert(s.quarter_turns==(turn%4) && s.viewport.zoom_index==6);
      assert(std::abs(s.viewport.center_x-.4f)<1e-6f && std::abs(s.viewport.center_y-.6f)<1e-6f);
    }
    assert(viewer_decodes==0);
    if(touch) f.Tap(f.Control("rot <"));else f.Input(KEY_L,KEY_L);
    f.Input(0);assert(s.quarter_turns==3);
    f.Input(KEY_X,KEY_X);assert(s.quarter_turns==3 && s.viewport.zoom_index==2);
    const auto angle=s.quarter_turns;f.reader.SuspendImageViewer();assert(s.quarter_turns==angle);
  }
}
void TestRectangularRotationScale() {
  viewer_gpu_available=true;
  Fixture f(2,1000,1500);auto &s=*f.reader.image_viewer_;
  s.viewport.zoom_index=4;f.Draw();
  assert(std::abs(viewer_gpu_viewport.height-.5f)<1e-5f);
  const unsigned uploads=viewer_gpu_upload_attempts;
  viewer_decodes=0;f.Input(KEY_R,KEY_R);
  assert(std::abs(viewer_gpu_viewport.width-.75f)<1e-5f);
  assert(std::abs(viewer_gpu_viewport.height-5.f/6.f)<1e-5f);
  assert(viewer_decodes==0 && viewer_gpu_upload_attempts==uploads);
  f.Input(KEY_X,KEY_X);
  assert(s.quarter_turns==1 && viewer_gpu_viewport.width==1 && viewer_gpu_viewport.height==1);
  f.Input(KEY_R,KEY_R);
  assert(std::abs(viewer_gpu_viewport.width-1.f)<1e-5f);
  assert(std::abs(viewer_gpu_viewport.height-2.f/3.f)<1e-5f);
  viewer_gpu_available=false;
}
// One-handed: the D-pad key that enters link focus also closes the viewer and
// no longer pans; the other D-pad keys keep panning (issue #183).
void TestOneHandedDpadExit() {
  for (unsigned char orientation : {0, 1, 2}) {
    const bool landscape = orientation == 2;
    const u32 exit_key = landscape ? KEY_DUP : KEY_DLEFT;
    const u32 pan_key = landscape ? KEY_DDOWN : KEY_DRIGHT;
    {
      Fixture f(orientation);
      f.app.prefs->control_scheme_portrait = CONTROL_SCHEME_ONE_HANDED;
      f.app.prefs->control_scheme_landscape = CONTROL_SCHEME_ONE_HANDED;
      auto &s = *f.reader.image_viewer_;
      s.viewport.zoom_index = 4;
      f.Draw();
      // Holding the exit key from a previous frame must not pan.
      f.Input(0, exit_key);
      assert(!s.viewport.interaction_active);
      assert(s.viewport.center_x == 0.5f && s.viewport.center_y == 0.5f);
      f.Input(pan_key, pan_key);
      assert(s.viewport.interaction_active);
      f.Input(0);
      f.Input(exit_key, exit_key);
      assert(f.app.mode == AppMode::Book && !f.reader.image_viewer_);
    }
    {
      // Default scheme: the same key pans and keeps the viewer open.
      Fixture f(orientation);
      auto &s = *f.reader.image_viewer_;
      s.viewport.zoom_index = 4;
      f.Draw();
      f.Input(exit_key, exit_key);
      assert(f.app.mode == AppMode::ImageViewer && f.reader.image_viewer_);
      assert(s.viewport.interaction_active);
    }
  }
}
int main(int argc, char **argv) {
  TestOneHandedDpadExit();
  TestRectangularRotationScale();
  TestRotation();
  TestGpuOnlyViewer();
  {
    Fixture f(0);
    f.reader.image_viewer_->loading=true;
    viewer_gpu_upload_attempts=0;
    f.reader.DrawImageViewer();
    assert(viewer_gpu_upload_attempts==0 && "loading must not re-upload the previous image before replacement decode");
  }
  {
    Fixture f(0);
    auto &s=*f.reader.image_viewer_;
    s.viewport.zoom_index=4;
    s.preview.width=s.overview.width; s.preview.height=s.overview.height;
    s.preview.pixels.reset(new u16[(size_t)s.preview.width*s.preview.height]());
    s.preview_ready=true;
    f.Draw();
    f.app.ts->screenbottom_cache_generation=s.preview_expected_generation;
    bottom_blit_pixels=0;
    f.Input(KEY_DRIGHT,KEY_DRIGHT);
    assert(bottom_blit_pixels==0 && "resident pan must restore border strips, not blit the full preview");
  }
  if (argc == 1 || strcmp(argv[1], "layout") == 0)
    TestLayout();
  TestFormats();
  if (argc == 1 || strcmp(argv[1], "actions") == 0)
    TestActions();
  if (argc == 1 || strcmp(argv[1], "unavailable") == 0)
    TestUnavailableControls();
  if (argc == 1 || strcmp(argv[1], "touch") == 0)
    TestTouchOwnership();
  if (argc == 1 || strcmp(argv[1], "pan") == 0)
    TestPanRetainsControlsUntilStatusChanges();
  puts("PASS: image viewer controls, bounded layout and touch ownership");
}
