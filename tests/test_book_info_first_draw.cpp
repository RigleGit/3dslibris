// Book information must be drawn by itself when it opens: the frame that opens
// it presents the settings screen and clears the dirty flags.
#include "app/app_mode.h"
#include "app/frame_input.h"
#include "shared/book_format_label.h"
#include "shared/orientation_utils.h"
#include "shared/text_wrap_utils.h"
#include "stats/reading_stats.h"
#include "ui/screen_layout_constants.h"

#include <3ds.h>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

enum { UI_BUTTON_ICON_PREV, UI_BUTTON_ICON_NEXT, UI_BUTTON_ICON_BACK };
enum { TEXT_STYLE_BROWSER };
#ifndef KEY_A
enum { KEY_A = 1, KEY_B = 2, KEY_SELECT = 4, KEY_START = 8, KEY_Y = 0x800,
       KEY_TOUCH = 0x100000 };
#endif

struct Button {
  void Move(int, int) {}
  void Resize(int, int) {}
  void Label(const char *) {}
  void PlaceInFooter(int, int, int, int, const char *) {}
  void Draw(bool) {}
  bool EnclosesPoint(u16, u16) const { return false; }
};
struct Text {
  u16 *screenbottom = nullptr;
  bool dirty = false;
  int titles = 0;
  bool HasDirtyScreens() const { return dirty; }
  void MarkScreenDirty(u16 *) { dirty = true; }
  void ClearScreen() { dirty = true; }
  void SetScreen(u16 *) {}
  int GetHeight() const { return 12; }
  int GetStyle() const { return 0; }
  void SetStyle(int) {}
  void SetPen(int, int) {}
  void PrintString(const char *s, int = 0) {
    titles += std::string(s) == "book information";
  }
};
struct Chapter {};
struct Book {
  std::vector<Chapter> chapters;
  const char *GetTitle() const { return "Title"; }
  std::string GetAuthor() const { return "Author"; }
  std::string GetSeries() const { return ""; }
  std::string GetLanguage() const { return "en"; }
  std::string GetPublisher() const { return ""; }
  std::string GetPublished() const { return ""; }
  std::string GetSubjects() const { return ""; }
  std::string GetDescription() const { return ""; }
  const char *GetFolderName() const { return "/book"; }
  const char *GetFileName() const { return "a.epub"; }
  int GetPageCount() const { return 3; }
  int GetPosition() const { return 0; }
  uint32_t GetLastOpenedTime() const { return 0; }
  const std::vector<Chapter> &GetChapters() const { return chapters; }
};
struct StyledRenderLine {
  std::string text;
  int style;
};
static std::vector<StyledRenderLine>
BuildNormalizedDescriptionRenderLines(Text *, const std::string &, int) {
  return {};
}
static std::vector<std::string> WrapToWidth(Text *, const std::string &text,
                                            int, int) {
  return {text};
}
static const char *DisplayOrDash(const std::string &value) {
  return value.empty() ? "-" : value.c_str();
}
static std::string FormatTimestampLabel(uint32_t) { return "never"; }

struct App {
  struct { u32 up, down, dup, ddown, l, r, x; } key = {16, 32, 64, 128, 256,
                                                       512, 1024};
  struct { Book *bookcurrent; } reader_state_ = {nullptr};
  struct {
    AppMode mode = AppMode::Prefs;
    u8 book_info_page = 0;
    bool book_info_dirty = false;
  } nav_;
  std::unique_ptr<Text> ts{new Text};
  Button buttonprev, buttonback, buttonnext;
  reading_stats::Store stats;
  int portrait_orientation = 0, render_orientation = 0;
  const reading_stats::Store &ReadingStats() const { return stats; }
  void ToggleBookFinished(Book *) {}
  void PrintStatus(const char *) {}
  void ShowSettingsView(bool) { nav_.mode = AppMode::Prefs; }
  void ApplyRenderOrientation(int) {}
  void SetMode(AppMode mode) { nav_.mode = mode; }
  void DrawBottomGradientBackground() {}
  touchPosition MapTouch(const FrameInput &) const { return touchPosition(); }
  void ShowBookInfoView();
  void RunBookInfoFrame(const FrameInput &input);
};

#include "book_info.inc"

int main() {
  App app;
  Book book;
  app.reader_state_.bookcurrent = &book;
  const FrameInput idle(0, 0, false, 0, 0, 0);
  for (int visit = 1; visit <= 2; ++visit) {
    app.ShowBookInfoView();
    app.ts->dirty = false; // the opening frame is presented
    app.RunBookInfoFrame(idle);
    if (app.ts->titles != visit) {
      fprintf(stderr, "FAIL: book information not drawn on opening %d\n", visit);
      return 1;
    }
    assert(app.ts->dirty && "and is presented");
    app.ts->dirty = false;
    app.RunBookInfoFrame(idle);
    assert(app.ts->titles == visit && "an idle frame does not redraw");
    app.ShowSettingsView(true);
  }
  puts("PASS: book information is drawn as soon as it opens");
}
