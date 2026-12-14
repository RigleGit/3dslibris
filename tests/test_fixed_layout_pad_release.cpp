#include "reader/reader_layout_state.h"
#include "reader/reader_controls.h"
#include "app/frame_input.h"
#include "app/screen_idle_controller.h"
#include "app/status_layout_utils.h"
#include "formats/common/pdf_view_utils.h"
#include "shared/orientation_utils.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <vector>
struct circlePosition { int dx, dy; };
struct touchPosition { unsigned short px, py; };
static const uint32_t KEY_TOUCH=1u << 20;
static circlePosition pad={0, 0}, stick={0, 0};
void hidCircleRead(circlePosition *p) { *p=pad; }
void hidCstickRead(circlePosition *p) { *p=stick; }
static uint64_t now=100;
uint64_t osGetTime() { return now; }
struct Prefs { void Write() {} };
struct App {
  bool touch=false, new3ds=true;
  reader::ReaderLayoutState reader_layout;
  int last_x=-1, last_y=-1;
  uint64_t ready_at=0;
  struct { uint32_t r=0, l=0, zl=0, zr=0; } key;
  Prefs settings; Prefs *prefs=&settings;
  bool IsPdfTouchDragActive() const { return touch; }
  bool IsNew3dsDevice() const { return new3ds; }
  void SetPdfTouchDragActive(bool v) { touch=v; }
  void SetPdfTouchLastX(int v) { last_x=v; }
  void SetPdfTouchLastY(int v) { last_y=v; }
  int GetPdfTouchLastX() const { return last_x; }
  int GetPdfTouchLastY() const { return last_y; }
  void SetPdfDeferredReadyAtMs(uint64_t v) { ready_at=v; }
  uint64_t GetPdfDeferredReadyAtMs() const { return ready_at; }
  touchPosition MapTouch(const FrameInput &i) { return {(unsigned short)i.touch_raw_x, (unsigned short)i.touch_raw_y}; }
  int stick_frames=0;
  int GetPdfStickActiveFrames() const { return stick_frames; }
  void SetPdfStickActiveFrames(int v) { stick_frames=v; }
  int library_views=0, settings_views=0;
  void ShowLibraryView() { ++library_views; }
  void ShowSettingsView(bool) { ++settings_views; }
};
struct Book {
  bool interaction=false, can_move=true, pending=false;
  int damage=0;
  format_t format=FORMAT_PDF;
  std::vector<int> chapters;
  const std::vector<int> &GetChapters() const { return chapters; }
};
static const int TEXT_STYLE_BROWSER=1;
struct Text {
  bool screenright_dirty=false;
  struct { bool valid=false; int x0=0, y0=0, x1=0, y1=0; } screenright_dirty_rect;
  int style=7;
  int GetStyle() const { return style; }
  void SetStyle(int value) { style=value; }
  int GetHeight() const { assert(style == TEXT_STYLE_BROWSER); return 12; }
  int LogicalHeightFor(bool) const { return 320; }
};
static screen_idle::Controller *idle_instance=nullptr;
namespace screen_idle {
Controller *Instance() { return idle_instance; }
}
static std::vector<bool> draw_interactions;
static int pumps=0, pans=0, touch_moves=0;
static float last_pan_x=0.0f, last_pan_y=0.0f;
static uint32_t deferred_delay=20;
static bool turn_succeeds=false, zoom_succeeds=false;
static int turn_calls=0, turn_direction=0, zoom_step=0;
namespace book_renderer {
bool TranslateFixedLayoutViewport(Book *b, float x, float y) {
  ++pans; last_pan_x=x; last_pan_y=y; return b->can_move;
}
void SetFixedLayoutViewportInteraction(Book *b, bool active) { b->interaction=active; }
uint32_t GetFixedLayoutDeferredDelayMs(Book *) { return deferred_delay; }
bool ChangeFixedLayoutZoom(Book *, int step) { zoom_step=step; return zoom_succeeds; }
bool JumpFixedLayoutChapter(Book *, int) { return false; }
void ResetFixedLayoutViewportForNavigation(Book *) {}
bool MoveFixedLayoutViewportToPreview(Book *b, int, int) { ++touch_moves; return b->can_move; }
bool HasPendingFixedLayoutDeferredWork(Book *b) { return b->pending; }
bool PumpDeferredFixedLayoutWork(Book *, uint32_t budget) { assert(budget == 4); ++pumps; return true; }
}
namespace book_nav {
void DrawPage(Book *b, Text *t) {
  draw_interactions.push_back(b->interaction);
  t->screenright_dirty=true; t->screenright_dirty_rect.valid=true;
  t->screenright_dirty_rect.x0=20; t->screenright_dirty_rect.x1=160;
  t->screenright_dirty_rect.y0=b->damage == 1 ? 60 : b->damage == 3 ? 280 : 0;
  t->screenright_dirty_rect.y1=b->damage == 1 ? 160 : b->damage == 2 ? 15 : 320;
}
bool TurnPage(Book *, Text *, uint16_t *, uint16_t, int direction) {
  ++turn_calls; turn_direction=direction; return turn_succeeds;
}
}
#include "pad_helpers.inc"
namespace fixed_layout_input {
#include "pad_handler.inc"
}
static bool Frame(App &app, Book &book, Text &text, uint32_t down=0, uint32_t held=0, int x=0, int y=0, const ReaderControls *controls=nullptr) {
  text.screenright_dirty=false;
  text.screenright_dirty_rect.valid=false;
  const FrameInput input(down, held, (held & KEY_TOUCH) != 0, x, y, now);
  const ReaderControls empty={};
  const ReaderControls &ctrl=controls ? *controls : empty; uint16_t page=0;
  return fixed_layout_input::HandleInBook(app, &book, &text, input, &page, 1, ctrl);
}
struct TestKeys {
  uint32_t a, b, l, r, up, down, left, right;
  uint32_t dup, ddown, dleft, dright, zl, zr, start, select;
  uint32_t x, y;
};
static void TestControlRouting() {
  const TestKeys key={1u<<0, 1u<<1, 1u<<2, 1u<<3, 1u<<4, 1u<<5, 1u<<6, 1u<<7,
      1u<<8, 1u<<9, 1u<<10, 1u<<11, 1u<<12, 1u<<13, 1u<<14, 1u<<15, 1u<<16, 1u<<17};
  const ReaderControls portrait=BuildPortraitControls(key);
  const ReaderControls landscape=BuildLandscapeControls(key);
  // Distinct reflow constructor/repeat contracts remain focused mask checks.
  // They do not claim to execute the reflowable reader handler.
  assert(portrait.page_next == (key.a | key.r | key.down | key.ddown | key.zl));
  assert(portrait.page_prev == (key.b | key.l | key.up | key.dup | key.zr));
  assert(portrait.bookmark_next == (key.left | key.dleft));
  assert(portrait.bookmark_prev == (key.right | key.dright));
  assert(landscape.page_next == (key.a | key.r | key.right | key.dright | key.zl));
  assert(landscape.page_prev == (key.b | key.l | key.left | key.dleft | key.zr));
  assert(landscape.bookmark_next == (key.down | key.ddown) && landscape.link_next == landscape.bookmark_next);
  assert(landscape.bookmark_prev == (key.up | key.dup) && landscape.link_prev == landscape.bookmark_prev);
  assert(reader_input_utils::ReflowablePageRepeatKeys(key.down, key.ddown, true) == (key.down | key.ddown));
  assert(reader_input_utils::ReflowablePageRepeatKeys(key.down, key.ddown, false) == key.ddown);
  App app; Book book; Text text; app.key.r=key.r; app.key.l=key.l; app.key.zl=key.zl; app.key.zr=key.zr;
  turn_succeeds=true;
  for (const ReaderControls *controls : {&portrait, &landscape}) {
    for (format_t format : {FORMAT_PDF, FORMAT_CBZ, FORMAT_UNDEF, FORMAT_EPUB}) {
      book.format=format;
      for (uint32_t shoulder : {key.r, key.zl, key.l, key.zr}) {
        const int before=turn_calls;
        const bool eligible=format == FORMAT_PDF || format == FORMAT_CBZ;
        assert(Frame(app, book, text, shoulder, 0, 0, 0, controls) == eligible);
        assert(turn_calls == before + (eligible ? 1 : 0));
        if (eligible) assert(turn_direction == ((shoulder == key.r || shoulder == key.zl) ? 1 : -1));
      }
    }
    book.format=FORMAT_PDF;
    for (uint32_t key_down : {key.dright, key.dleft, key.ddown, key.dup}) {
      const int before=turn_calls;
      assert(Frame(app, book, text, key_down, 0, 0, 0, controls));
      assert(turn_calls == before + 1);
      assert(turn_direction == ((key_down == key.dright || key_down == key.ddown) ? 1 : -1));
    }
    zoom_succeeds=true;
    assert(Frame(app, book, text, key.a, 0, 0, 0, controls) && zoom_step == 1);
    assert(Frame(app, book, text, key.b, 0, 0, 0, controls) && zoom_step == -1);
    zoom_succeeds=false;
  }
  turn_succeeds=false; draw_interactions.clear();
}
static void TestPadPanDirection() {
  struct PanCase {
    unsigned char orientation;
    int raw_x, raw_y, want_x_sign, want_y_sign;
  };
  // Inputs are physical right/down. The resulting document movement must
  // follow the device rotation, with no rotation in native landscape mode.
  const PanCase cases[] = {
      {orientation_utils::ORIENT_TURNED_LEFT, 60, 0, 0, -1},
      {orientation_utils::ORIENT_TURNED_LEFT, 0, -60, 1, 0},
      {orientation_utils::ORIENT_TURNED_RIGHT, 60, 0, 0, 1},
      {orientation_utils::ORIENT_TURNED_RIGHT, 0, -60, -1, 0},
      {orientation_utils::ORIENT_LANDSCAPE, 60, 0, 1, 0},
      {orientation_utils::ORIENT_LANDSCAPE, 0, -60, 0, 1},
  };
  App app; Book book; Text text;
  for (const PanCase &test : cases) {
    app.reader_layout.orientation=test.orientation;
    for (bool use_cstick : {false, true}) {
      pad={0, 0}; stick={0, 0};
      Frame(app, book, text); // Release the preceding gesture.
      if (use_cstick) stick={test.raw_x, test.raw_y};
      else pad={test.raw_x, test.raw_y};
      const int before=pans;
      assert(Frame(app, book, text) && pans == before + 1);
      assert(test.want_x_sign ? last_pan_x * test.want_x_sign > 0.0f :
                               std::abs(last_pan_x) < 0.00001f);
      assert(test.want_y_sign ? last_pan_y * test.want_y_sign > 0.0f :
                               std::abs(last_pan_y) < 0.00001f);
    }
  }
  pad={0, 0}; stick={0, 0};
  Frame(app, book, text);
  draw_interactions.clear();
}
static void TestPanPreservesUndamagedHud() {
  App app; Book book; Text text;
  pad={0,0}; stick={0,0}; Frame(app, book, text);
  for (int damage : {0,1,2,3}) {
    book.damage=damage; book.pending=true;
    const int before_pumps=pumps;
    pad.dx=60;
    assert(Frame(app,book,text) == (damage != 1) &&
           "viewport-only redraws must preserve HUD; damaged HUD strips must repaint");
    assert(pumps == before_pumps && "drawing a viewport must defer background work even without a HUD redraw");
    assert(draw_interactions.back() && text.style == 7);
    book.pending=false; pad.dx=0;
    assert(Frame(app,book,text) == (damage != 1));
    assert(!draw_interactions.back());
  }
}
static bool IdleGet(uint32_t, uint32_t *raw, void *) { *raw=0x40; return true; }
static bool IdleSet(uint32_t, uint32_t, void *) { return true; }
static bool IdleLight(uint32_t, bool, void *) { return true; }
static void TestPadIgnoredWhileScreensIdle() {
  screen_idle::LcdOps ops={IdleGet, IdleSet, IdleLight, nullptr};
  screen_idle::Controller idle(ops);
  idle.Filter(FrameInput(0, 0, false, 0, 0, 0));
  idle.Filter(FrameInput(0, 0, false, 0, 0, 3 * 60000));
  assert(idle.state() == screen_idle::kDimmed);
  idle_instance=&idle;
  App app; Book book; Text text;
  pad={0, 0}; stick={0, 0}; Frame(app, book, text);
  const int before=pans;
  pad.dx=60; stick.dy=60;
  Frame(app, book, text);
  assert(pans == before && "dimmed screens must not pan from the sticks");
  idle.Filter(FrameInput(1, 1, false, 0, 0, 3 * 60000 + 16)); // wake, swallowing
  Frame(app, book, text);
  assert(pans == before && "the wake input must not pan");
  idle.Filter(FrameInput(0, 0, false, 0, 0, 3 * 60000 + 32)); // released
  assert(idle.AcceptsInput());
  Frame(app, book, text);
  assert(pans == before + 1);
  pad={0, 0}; stick={0, 0}; Frame(app, book, text);
  idle_instance=nullptr;
  draw_interactions.clear();
}
static void TestLeaveStopsFixedLayoutInput() {
  ReaderControls ctrl={}; ctrl.back_to_library=1u<<5; ctrl.open_settings=1u<<6;
  for (int target=0; target<2; ++target) {
    const uint32_t leave=target==0 ? ctrl.back_to_library : ctrl.open_settings;
    for (int mode=0; mode<1; ++mode) { // release and leave (a held touch keeps the drag branch)
      App app; Book book; Text text;
      pad={0,0}; stick={0,0};
      Frame(app, book, text, KEY_TOUCH, KEY_TOUCH, 30, 40, &ctrl);
      Frame(app, book, text, 0, KEY_TOUCH, 50, 60, &ctrl);
      assert(app.touch);
      draw_interactions.clear();
      Frame(app, book, text, leave, mode==1 ? KEY_TOUCH : 0, 50, 60, &ctrl);
      assert(app.library_views == (target==0) && app.settings_views == (target==1));
      assert(draw_interactions.empty() && "no draw after leaving the reader");
      assert(!app.touch && app.last_x == -1 && !book.interaction);
    }
    // Pad held while leaving: no pan/draw and the counter is cleared.
    App app; Book book; Text text; pad={0,0}; stick={0,0};
    pad.dx=60; Frame(app, book, text, 0, 0, 0, 0, &ctrl);
    assert(app.stick_frames > 0);
    draw_interactions.clear(); const int before=pans;
    Frame(app, book, text, leave, 0, 0, 0, &ctrl);
    assert(draw_interactions.empty() && pans == before && app.stick_frames == 0);
    pad={0,0};
  }
  // Releasing without leaving still draws exactly one final frame.
  App app; Book book; Text text; pad={0,0}; stick={0,0};
  Frame(app, book, text, KEY_TOUCH, KEY_TOUCH, 30, 40, &ctrl);
  draw_interactions.clear();
  Frame(app, book, text, 0, 0, 0, 0, &ctrl);
  assert(draw_interactions.size() == 1 && !draw_interactions[0]);
  // The stick counter belongs to App, not to a function static.
  App other; assert(other.stick_frames == 0);
  draw_interactions.clear(); touch_moves=0;
}
int main() {
  TestLeaveStopsFixedLayoutInput();
  TestControlRouting();
  TestPadIgnoredWhileScreensIdle();
  TestPadPanDirection();
  App app; Book book; Text text;
  assert(!Frame(app, book, text));
  pad.dx=60;
  assert(Frame(app, book, text)); assert(Frame(app, book, text));
  assert((draw_interactions == std::vector<bool>{true, true}));
  assert(app.ready_at == now + 20 && pumps == 0);
  pad.dx=0;
  assert(Frame(app, book, text));
  assert((draw_interactions == std::vector<bool>{true, true, false}));
  assert(!Frame(app, book, text) && draw_interactions.size() == 3);
  stick.dy=60; assert(Frame(app, book, text));
  book.can_move=false; assert(!Frame(app, book, text));
  stick.dy=0; assert(Frame(app, book, text));
  assert(!draw_interactions.back());
  pad.dx=20; stick.dy=36; // Both exact dead-zone boundaries.
  assert(!Frame(app, book, text));
  pad.dx=0; stick.dy=60; app.new3ds=false;
  assert(!Frame(app, book, text)); // Old hardware must not read C-Stick.
  app.new3ds=true; stick.dy=0; book.can_move=true; pad.dx=60;
  assert(Frame(app, book, text));
  const int pad_calls=pans;
  assert(Frame(app, book, text, KEY_TOUCH, KEY_TOUCH, 30, 40));
  assert(app.touch && app.last_x == 30 && app.last_y == 40 && pans == pad_calls);
  const size_t before_hold=draw_interactions.size();
  assert(!Frame(app, book, text, 0, KEY_TOUCH, 32, 42));
  assert(draw_interactions.size() == before_hold && touch_moves == 1);
  assert(Frame(app, book, text, 0, KEY_TOUCH, 35, 40));
  pad.dx=0;
  assert(Frame(app, book, text)); // Actual touch-release branch owns one draw.
  assert(!app.touch && app.last_x == -1 && app.last_y == -1 && !draw_interactions.back());
  const size_t after_release=draw_interactions.size();
  assert(!Frame(app, book, text) && draw_interactions.size() == after_release);
  book.pending=true; now=app.ready_at-1;
  assert(!Frame(app, book, text) && pumps == 0);
  now=app.ready_at;
  assert(!Frame(app, book, text, 1u) && pumps == 0); // Input takes priority over idle work.
  assert(Frame(app, book, text) && pumps == 1 && !draw_interactions.back());
  assert(app.ready_at == now + 20);
  now=app.ready_at; pad.dx=60;
  assert(Frame(app, book, text) && pumps == 1); // A pan redraw defers expensive work.
  TestPanPreservesUndamagedHud();
  puts("PASS: full input handler schedules interaction/release draws and eligible idle work");
}
