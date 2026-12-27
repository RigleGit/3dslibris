// Included by test_reading_position.cpp: the settings rows that open a screen,
// chosen after a change that lays the book out again.
struct SettingsController {
  App &app_;
  struct Dialog {
    App &app;
    void Open() { app.Show("go to page"); }
  } go_to_page_dialog_;
  explicit SettingsController(App &app) : app_(app), go_to_page_dialog_{app} {}
  int EffectiveButtonForSlot(int slot) const { return slot; }
  void PrefsHandlePress();
  void GoToPrefsPage(int) {}
  void PrefsRefreshButton(int) {}
  void PrefsFlipOrientation() {}
  void PrefsToggleHandedness() {}
  void ToggleCurrentBookMobiLineWrapFix() {}
  void ResetToDefaults() {}
  void ClearAllCaches() {}
};
#define UNUSED_ROW(name) \
  template <class... A> static void name(A &&...) {}
UNUSED_ROW(ToggleClockFormatSetting)
UNUSED_ROW(ToggleReopenLastBookSetting)
UNUSED_ROW(ToggleBrowserViewSetting)
UNUSED_ROW(ToggleEbookImagesSetting)
UNUSED_ROW(ToggleFixedLayoutReadingDirection)
UNUSED_ROW(ToggleCirclePadPageTurnSetting)
UNUSED_ROW(CycleLibrarySortSetting)
UNUSED_ROW(CycleTextAlignSetting)
UNUSED_ROW(ToggleHyphenationSetting)
UNUSED_ROW(CycleBookHyphenationSetting)
UNUSED_ROW(CycleDimScreensSetting)
UNUSED_ROW(CycleScreensOffSetting)
UNUSED_ROW(TogglePublisherTextIndentSetting)
UNUSED_ROW(TogglePublisherBlockMarginsSetting)
UNUSED_ROW(TogglePublisherHorizontalMarginsSetting)
#undef UNUSED_ROW

namespace settings {
template <class... A> static void CycleColorMode(A &&...) {}
} // namespace settings

#include "settings_row.inc"

void App::PrefsHandlePress() { settings->PrefsHandlePress(); }
u8 App::OpenBook() { return reader->OpenBook(); }

static const struct {
  int button;
  const char *screen;
} kRows[] = {{PREFS_BUTTON_INDEX, "index"},
             {PREFS_BUTTON_BOOKMARKS, "bookmarks"},
             {PREFS_ACTION_GO_TO_PAGE, "go to page"},
             {PREFS_BUTTON_SEARCH, "search"}};

// Chooses a row in the book settings and runs the frames any opening needs.
static void Choose(Session &s, SettingsController &settings, int button,
                   const FrameInput &input = FrameInput()) {
  s.app.settings = &settings;
  s.app.mode = AppMode::Prefs;
  s.app.from_book = true;
  s.app.row = button;
  settings.PrefsHandlePress();
  for (int frame = 0; s.app.mode == AppMode::Opening && frame < 5; ++frame)
    s.reader.AdvanceCachePreparation(input);
}

static void TestSettingsRowsAfterRelayout(const char *name) {
  for (const auto &row : kRows) {
    Start(Entry(name, "page=\"41\" pages=\"80\"", MARKS));
    Session s;
    Book &book = std::string(name) == "a.txt" ? s.a : s.e;
    SettingsController settings(s.app);
    assert(s.Open(book) == 0);
    s.SetLetterSize(16);
    Choose(s, settings, row.button);
    // Asked once, shown once, over the pages of the new layout.
    assert(s.app.shown == std::vector<std::string>{row.screen});
    assert(s.app.shown_pages == 120 && s.app.shown_first_mark == 15);
    // Opening again shows nothing on its own.
    assert(s.Open(s.b) == 0 && s.Open(book) == 0);
    assert(s.app.shown.size() == 1);
  }
}

// A cancelled or failed opening forgets what was asked.
static void TestSettingsRowForgotten(const char *name) {
  for (int cancelled = 0; cancelled < 2; ++cancelled) {
    Start(Entry(name, "page=\"41\" pages=\"80\""));
    Session s;
    Book &book = std::string(name) == "a.txt" ? s.a : s.e;
    SettingsController settings(s.app);
    assert(s.Open(book) == 0);
    if (cancelled && book.format != FORMAT_EPUB)
      continue; // a synchronous open cannot be cancelled from the pad
    s.SetLetterSize(cancelled ? 16 : 10); // at 10 the parse fails
    FrameInput input;
    input.keys_down = cancelled ? s.app.key.b : 0;
    Choose(s, settings, PREFS_BUTTON_INDEX, input);
    if (s.app.mode == AppMode::Opening) { // B leaves the error screen
      input.keys_down = s.app.key.b;
      s.reader.AdvanceCachePreparation(input);
    }
    assert(s.app.mode == AppMode::Browser && s.app.shown.empty());
    s.SetLetterSize(16);
    assert(s.Open(s.b) == 0 && s.Open(book) == 0);
    assert(s.app.shown.empty());
  }
}
