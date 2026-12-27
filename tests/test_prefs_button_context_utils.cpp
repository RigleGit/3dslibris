#include "reader/reader_layout_state.h"
#include "settings/prefs_button_context_utils.h"
#include "test_assert.h"
#include "settings/color_mode_cycle.h"
#include "ui/ui_button_skin.h"
#include "settings/prefs_action_utils.h"
#include "settings/prefs_input_utils.h"
#include "settings/prefs_style_value_utils.h"
#include <cassert>
#define DBG_LOGF(...) ((void)0)
struct Prefs {
  bool time24h=true, disable_ebook_images=false; int writes=0;
  void RequestWrite() { ++writes; }
};
struct Text {
  int color=0, redraws=0;
  int GetColorMode() const { return color; }
  void SetColorMode(int v) { color=v; }
  void MarkAllScreensDirty() { ++redraws; }
};
struct App {
  Prefs *prefs=nullptr; bool reopen=false; u8 colorMode=0; int layout_dirty=0;
  reader::ReaderLayoutState reader_layout;
  void MarkBookLayoutDirty() { ++layout_dirty; }
  Text *ts=nullptr;
  void SetColorMode(int mode);
};
struct Book {
  bool reflowable=true; int indent=-1, block=-1, horizontal=-1, text_align=-1;
  bool UsesTextLayoutSettings() const { return reflowable; }
  int GetStylePublisherTextIndentOverride() const { return indent; }
  int GetStylePublisherBlockMarginsOverride() const { return block; }
  int GetStylePublisherHorizontalMarginsOverride() const { return horizontal; }
  std::string hyphenation;
  const std::string &GetHyphenationOverride() const { return hyphenation; }
  void SetHyphenationOverride(const std::string &v) { hyphenation=v; }
  int GetStyleTextAlignOverride() const { return text_align; }
  void SetStyleTextAlignOverride(int v) { text_align=v; }
  void SetStylePublisherTextIndentOverride(int v) { indent=v; }
  void SetStylePublisherBlockMarginsOverride(int v) { block=v; }
  void SetStylePublisherHorizontalMarginsOverride(int v) { horizontal=v; }
};
static int skin_color=-1;
void UiButtonSkin_SetColorMode(int v) { skin_color=v; }
#include "set_color_mode.inc"
#include "prefs_actions_under_test.inc"

namespace {

bool HasButton(const settings::PrefsPageContext &page, int button) {
  const unsigned char count = settings::PrefsPageButtonCount(page);
  for (unsigned char slot = 0; slot < count; ++slot) {
    if (settings::PrefsPageButtonForSlot(page, slot) == button)
      return true;
  }
  return false;
}

// Book rows outside the style page: page 0, plus page 2 in reflow books.
bool HasMainBookButton(settings::PrefsPageContext page, int button) {
  page.page = 0;
  if (HasButton(page, button)) return true;
  page.page = 2;
  return settings::BookPrefsPageCount(page.fixed_layout) > 2 &&
         HasButton(page, button);
}

void CheckDrawablePage(const settings::PrefsPageContext &page) {
  const unsigned char count = settings::PrefsPageButtonCount(page);
  test::ExpectTrue("page has between one and eight rows", count > 0 && count <= 8);
  const int pitch = settings::PrefsRowPitch(count);
  // The footer is at y=296 with eight pixels of upward touch slack.
  test::ExpectTrue("last row clears footer touch region",
                   (count - 1) * pitch + (pitch - 2) < 288);
  for (unsigned char slot = 0; slot < count; ++slot) {
    const int id = settings::PrefsPageButtonForSlot(page, slot);
    const int button = settings::PrefsButtonIndexForAction(id);
    test::ExpectTrue("row indexes an existing preference button",
                     button >= 0 && button < PREFS_BUTTON_COUNT);
    for (unsigned char previous = 0; previous < slot; ++previous) {
      test::ExpectNe("a preference cannot occupy two rows", id,
                     settings::PrefsPageButtonForSlot(page, previous));
      test::ExpectNe("visible actions do not overwrite each other's button", button,
          settings::PrefsButtonIndexForAction(
              settings::PrefsPageButtonForSlot(page, previous)));
    }
  }
}

} // namespace

static void TestSettingsActions() {
  App app; Prefs prefs; Text text; Book book; app.prefs=&prefs;
  app.ts=&text;
  ToggleClockFormatSetting(&prefs);
  assert(!prefs.time24h && prefs.writes == 1);
  ToggleClockFormatSetting(&prefs);
  assert(prefs.time24h && prefs.writes == 2);
  ToggleReopenLastBookSetting(&app);
  assert(app.reopen && prefs.writes == 3);
  // The real action keeps text, button skin and App color synchronized.
  for (int color : {2, 5, -1, 8}) {
    text.color=color; const int redraws=text.redraws, requested=prefs.writes;
    settings::CycleColorMode(app);
    const int expected=color == 2 ? 3 : 0;
    assert(text.color == expected && app.colorMode == expected && skin_color == expected);
    assert(prefs.writes == requested + 1);
    assert(text.redraws == redraws + 1);
  }
  // Per-book tri-state changes must leave global defaults untouched and
  // request both relayout and a pending write through the actual actions.
  void (*actions[])(App *, Book *, bool) = {
      TogglePublisherTextIndentSetting, TogglePublisherBlockMarginsSetting,
      TogglePublisherHorizontalMarginsSetting};
  for (auto action : actions) {
    app.reader_layout.publisher_text_indent=app.reader_layout.publisher_block_margins=app.reader_layout.publisher_horizontal_margins=false;
    for (int value : {-1, 0, 1, 4}) {
      book.indent=book.block=book.horizontal=value;
      const int writes=prefs.writes, dirty=app.layout_dirty;
      action(&app, &book, true);
      const int changed=action == TogglePublisherTextIndentSetting ? book.indent
          : action == TogglePublisherBlockMarginsSetting ? book.block : book.horizontal;
      assert(changed == (value < 0 ? 0 : value == 0 ? 1 : -1));
      assert(!app.reader_layout.publisher_text_indent && !app.reader_layout.publisher_block_margins && !app.reader_layout.publisher_horizontal_margins);
      assert(prefs.writes == writes + 1 && app.layout_dirty == dirty + 1);
    }
    action(&app, nullptr, false);
    const bool enabled=action == TogglePublisherTextIndentSetting ? app.reader_layout.publisher_text_indent
        : action == TogglePublisherBlockMarginsSetting ? app.reader_layout.publisher_block_margins : app.reader_layout.publisher_horizontal_margins;
    assert(enabled);
  }
  // Text alignment cycles Editorial > Left > Justify; a book adds "inherit".
  app.reader_layout.text_align_mode=0; book.reflowable=true; book.text_align=-1;
  for (int expected : {1, 2, 0, 1}) {
    const int writes_before=prefs.writes, dirty_before=app.layout_dirty;
    CycleTextAlignSetting(&app, &book, false);
    assert(app.reader_layout.text_align_mode == expected && book.text_align == -1);
    assert(prefs.writes == writes_before + 1 && app.layout_dirty == dirty_before + 1);
  }
  app.reader_layout.text_align_mode=1;
  for (int expected : {0, 1, 2, -1, 0}) {
    const int writes_before=prefs.writes, dirty_before=app.layout_dirty;
    CycleTextAlignSetting(&app, &book, true);
    assert(book.text_align == expected && app.reader_layout.text_align_mode == 1);
    assert(prefs.writes == writes_before + 1 && app.layout_dirty == dirty_before + 1);
  }
  book.reflowable=false; book.text_align=-1; app.reader_layout.text_align_mode=0;
  CycleTextAlignSetting(&app, &book, true);
  assert(book.text_align == -1 && app.reader_layout.text_align_mode == 1);
  book.reflowable=true;
  CycleTextAlignSetting(nullptr, &book, true);
  assert(settings::NextTextAlignMode(-1, true) == 0 && settings::NextTextAlignMode(5, false) == 0);
  assert(settings::TextAlignValueLabel(false, true, -1, 2) == "justify");
  assert(settings::TextAlignValueLabel(true, true, -1, 1) == "inherit left");
  assert(settings::TextAlignValueLabel(true, true, 2, 1) == "justify");
  assert(settings::TextAlignValueLabel(true, false, 2, 0) == "editorial");
  assert(settings::TextAlignValueLabel(false, true, 9, 9) == "editorial");
  // Per-book hyphenation: automatic > off > every language > automatic.
  for (const char *expected : {"off", "en-us", "en-gb", "es", "fr", "de", "it", "pt", "ca", ""}) {
    const int writes_before=prefs.writes, dirty_before=app.layout_dirty;
    CycleBookHyphenationSetting(&app, &book);
    assert(book.hyphenation == expected && app.reader_layout.hyphenation);
    assert(prefs.writes == writes_before + 1 && app.layout_dirty == dirty_before + 1);
  }
  CycleBookHyphenationSetting(&app, nullptr);
  assert(settings::BookHyphenationValueLabel("", "en-us") == "auto (English US)");
  assert(settings::BookHyphenationValueLabel("", "") == "auto (none)");
  assert(settings::BookHyphenationValueLabel("off", "") == "off");
  assert(settings::BookHyphenationValueLabel("es", "es") == "Spanish");
  const int image_writes=prefs.writes, image_dirty=app.layout_dirty;
  ToggleEbookImagesSetting(&app);
  assert(prefs.disable_ebook_images && prefs.writes==image_writes+1 && app.layout_dirty==image_dirty+1);
  ToggleEbookImagesSetting(&app);
  assert(!prefs.disable_ebook_images && prefs.writes==image_writes+2 && app.layout_dirty==image_dirty+2);
  const int writes=prefs.writes;
  ToggleEbookImagesSetting(nullptr);
  ToggleClockFormatSetting(nullptr); ToggleReopenLastBookSetting(nullptr);
  TogglePublisherTextIndentSetting(nullptr, &book, true);
  app.ts=nullptr;
  settings::CycleColorMode(app);
  assert(prefs.writes == writes);
}
static void TestSettingsInputContext() {
  const uint32_t back=1, select=2, y=4, start=8, action=16;
  for (bool book : {false, true}) {
    for (uint32_t key : {back, select, y, start, action}) {
      assert(prefs_input_utils::ShouldReturnFromPrefs(key, book, back, select, y, start)
          == (key != action && (key != start || !book)));
    }
  }
  // This retains the independent overlay mode-admission contract; it does
  // not simulate the go-to-page dialog or runtime settings controller.
  for (bool dirty : {false, true}) {
    assert(prefs_input_utils::ShouldRedrawPrefsAfterOverlayInput(dirty, true) == dirty);
    assert(!prefs_input_utils::ShouldRedrawPrefsAfterOverlayInput(dirty, false));
  }
}
int main() {
  for (bool from_book : {false,true}) for(bool fixed : {false,true})
    for(bool option : {false,true}) for(int page : {0,1,2}) {
      settings::PrefsPageContext context;
      context.from_book=from_book; context.fixed_layout=fixed;
      context.include_line_wrap_fix=option; context.page=page;
      const unsigned count=settings::PrefsPageButtonCount(context);
      for(unsigned slot=count;slot<256;++slot)
        test::ExpectEq("out-of-range preference row has no action",
            settings::PrefsPageButtonForSlot(context,(unsigned char)slot),-1);
    }
  TestSettingsActions();
  TestSettingsInputContext();
  settings::PrefsPageContext page;
  test::ExpectEq("new settings view starts on the general page",
                 settings::PrefsPageButtonForSlot(page, 0),
                 PREFS_BUTTON_STYLE_CUSTOMIZATION);
  // A book may still be open while viewing general preferences. Its format
  // must not hide global options or expose per-book navigation actions.
  for (int flags = 0; flags < 4; ++flags) {
    page.can_go_to_page = true;
    page.fixed_layout = (flags & 1) != 0;
    page.include_line_wrap_fix = (flags & 2) != 0;
    for (int p = 0; p < 3; ++p) {
      page.page = p;
      CheckDrawablePage(page);
        test::ExpectTrue("library search appears on the global general page",
            HasButton(page, PREFS_BUTTON_SEARCH) ==
            (page.page == 0));
      test::ExpectTrue("preload belongs only to global GENERAL",
                        HasButton(page, PREFS_BUTTON_PRELOAD) == (page.page == 0));
      test::ExpectFalse("general preferences exclude bookmarks",
                        HasButton(page, PREFS_BUTTON_BOOKMARKS));
      test::ExpectFalse("general preferences exclude book information",
                        HasButton(page, PREFS_BUTTON_BOOK_INFO));
      test::ExpectFalse("an open book does not replace the global clock action",
                        HasButton(page, PREFS_ACTION_GO_TO_PAGE));
    }
    page.page = 1;
    test::ExpectTrue("image toggle belongs to global style settings",
                     HasButton(page, PREFS_BUTTON_DISABLE_EBOOK_IMAGES));
    test::ExpectTrue("global style controls keep font configuration",
                     HasButton(page, PREFS_BUTTON_FONT_CONFIG));
    test::ExpectTrue("global style controls keep side margins",
                     HasButton(page, PREFS_BUTTON_PUBLISHER_HORIZONTAL_MARGINS));
    page.page = 2;
    test::ExpectTrue("global options keep reopen-last-book",
                     HasButton(page, PREFS_BUTTON_REOPEN_LAST_BOOK));
    test::ExpectTrue("control schemes are global options",
                     HasButton(page, PREFS_BUTTON_CONTROL_SCHEME) &&
                     HasButton(page, PREFS_ACTION_CONTROL_SCHEME_LANDSCAPE));
    // Five rows keep the roomy pitch; no global page lists more than eight.
    test::ExpectEq("global options page row count",
                   settings::PrefsPageButtonCount(page), 5);
    test::ExpectEq("five rows use the roomy pitch",
                   settings::PrefsRowPitch(settings::PrefsPageButtonCount(page)), 38);
    page.page = 3;
    test::ExpectTrue("Circle Pad remains a global option",
                     HasButton(page, PREFS_BUTTON_CIRCLE_PAD_PAGE_TURN));
    test::ExpectTrue("hyphenation is a global option with its own action id",
                     HasButton(page, PREFS_ACTION_HYPHENATION));
    test::ExpectEq("hyphenation borrows an off-page visual button",
                   settings::PrefsButtonIndexForAction(PREFS_ACTION_HYPHENATION),
                   PREFS_BUTTON_LIBRARY_VIEW);
    test::ExpectTrue("page 3 stays within eight rows",
                     settings::PrefsPageButtonCount(page) <= 8);
    test::ExpectTrue("global options keep reset and cache cleanup",
                     HasButton(page, PREFS_BUTTON_RESET_DEFAULTS) &&
                     HasButton(page, PREFS_BUTTON_CLEAR_CACHE));
    test::ExpectTrue("text alignment is a global option",
                     HasButton(page, PREFS_BUTTON_TEXT_ALIGN));
    test::ExpectTrue("reading statistics are a global option",
                     HasButton(page, PREFS_BUTTON_READING_STATS));
    test::ExpectTrue("screen idle options are global options",
                     HasButton(page, PREFS_ACTION_DIM_SCREENS) &&
                     HasButton(page, PREFS_ACTION_SCREENS_OFF));
    {
      const int dim = settings::PrefsButtonIndexForAction(PREFS_ACTION_DIM_SCREENS);
      const int off = settings::PrefsButtonIndexForAction(PREFS_ACTION_SCREENS_OFF);
      const int hyph = settings::PrefsButtonIndexForAction(PREFS_ACTION_HYPHENATION);
      test::ExpectTrue("idle actions borrow valid buttons", dim >= 0 && off >= 0);
      test::ExpectTrue("idle buttons are distinct",
                       dim != off && dim != hyph && off != hyph);
      test::ExpectTrue("idle buttons are not shown on page 3",
                       !HasButton(page, dim) && !HasButton(page, off));
    }
    test::ExpectEq("fourth page row count",
                   settings::PrefsPageButtonCount(page), 8);
    test::ExpectEq("fourth page uses the 36px pitch",
                   settings::PrefsRowPitch(settings::PrefsPageButtonCount(page)), 36);
    test::ExpectEq("reset stays second to last",
                   settings::PrefsPageButtonForSlot(page, 6), PREFS_BUTTON_RESET_DEFAULTS);
    test::ExpectEq("clear cache stays last",
                   settings::PrefsPageButtonForSlot(page, 7), PREFS_BUTTON_CLEAR_CACHE);
    // Eight rows use 36px pitch (34px boxes hold two 12px lines).
    test::ExpectEq("eight rows pitch", settings::PrefsRowPitch(8), 36);
    test::ExpectEq("seven rows pitch", settings::PrefsRowPitch(7), 38);
  }

  page.from_book = true;
  for (int fixed = 0; fixed < 2; ++fixed) {
    page.fixed_layout = fixed != 0;
    for (int wrap = 0; wrap < 2; ++wrap) {
      page.include_line_wrap_fix = wrap != 0;
      page.page = 0;
      CheckDrawablePage(page);
      test::ExpectEq("only reflow books have a third page",
                     settings::BookPrefsPageCount(page.fixed_layout), fixed ? 2 : 3);
      test::ExpectTrue("index and bookmarks stay on the first page",
                       HasButton(page, PREFS_BUTTON_INDEX) &&
                       HasButton(page, PREFS_BUTTON_BOOKMARKS));
      if (!fixed) {
        page.page = 2;
        CheckDrawablePage(page);
        test::ExpectEq("third page rows", settings::PrefsPageButtonCount(page), 2);
        test::ExpectEq("third page starts with text alignment",
                       settings::PrefsPageButtonForSlot(page, 0), PREFS_BUTTON_TEXT_ALIGN);
        test::ExpectEq("hyphenation follows text alignment",
                       settings::PrefsPageButtonForSlot(page, 1), PREFS_ACTION_BOOK_HYPHENATION);
        page.page = 0;
      }
      test::ExpectTrue("per-book hyphenation belongs to reflow books",
                       HasMainBookButton(page, PREFS_ACTION_BOOK_HYPHENATION) == (fixed == 0));
        test::ExpectTrue("search only appears for reflow book actions",
            HasMainBookButton(page, PREFS_BUTTON_SEARCH) ==
            (page.from_book && !page.fixed_layout && page.page == 0));
      test::ExpectFalse("preload excluded from book preferences",
                        HasMainBookButton(page, PREFS_BUTTON_PRELOAD));
      test::ExpectTrue("book navigation remains available",
                       HasMainBookButton(page, PREFS_BUTTON_BOOK_INFO) &&
                       HasMainBookButton(page, PREFS_BUTTON_INDEX) &&
                       HasMainBookButton(page, PREFS_BUTTON_BOOKMARKS));
      test::ExpectFalse("book page excludes global Circle Pad setting",
                        HasMainBookButton(page, PREFS_BUTTON_CIRCLE_PAD_PAGE_TURN));
      test::ExpectTrue("per-book text alignment belongs to reflow books",
                       HasMainBookButton(page, PREFS_BUTTON_TEXT_ALIGN) == (fixed == 0));
      test::ExpectTrue("optional line-wrap slot is present only when requested",
                       HasMainBookButton(page, PREFS_ACTION_MOBI_LINE_WRAP_FIX) == (wrap != 0));
      test::ExpectFalse("book controls do not expose the library-view action",
                        HasMainBookButton(page, PREFS_BUTTON_LIBRARY_VIEW));
      test::ExpectTrue("a paginated book exposes navigation rather than the clock",
                       HasMainBookButton(page, PREFS_ACTION_GO_TO_PAGE) &&
                       !HasMainBookButton(page, PREFS_BUTTON_TIME24H));
      if (wrap) {
        test::ExpectEq("line-wrap action precedes normal book controls",
                       settings::PrefsPageButtonForSlot(page, 1),
                       PREFS_ACTION_MOBI_LINE_WRAP_FIX);
      }
      page.page = 1;
      CheckDrawablePage(page);
      test::ExpectFalse("book settings do not create a per-book image override",
                        HasButton(page, PREFS_BUTTON_DISABLE_EBOOK_IMAGES));
        test::ExpectTrue("search only appears for reflow book actions",
            HasButton(page, PREFS_BUTTON_SEARCH) ==
            (page.from_book && !page.fixed_layout && page.page == 0));
      test::ExpectTrue("both layouts retain orientation and handedness",
                       HasButton(page, PREFS_BUTTON_ORIENTATION) &&
                       HasButton(page, PREFS_BUTTON_HANDEDNESS));
      test::ExpectFalse("style page excludes global Circle Pad setting",
                        HasButton(page, PREFS_BUTTON_CIRCLE_PAD_PAGE_TURN));
      test::ExpectTrue("reading direction belongs to fixed-layout settings",
                       HasButton(page, PREFS_ACTION_READING_DIRECTION) == (fixed != 0));
      const int typography[] = {PREFS_BUTTON_FONTSIZE, PREFS_BUTTON_LINE_SPACING,
          PREFS_BUTTON_PARASPACING, PREFS_BUTTON_PUBLISHER_TEXT_INDENT,
          PREFS_BUTTON_PUBLISHER_BLOCK_MARGINS,
          PREFS_BUTTON_PUBLISHER_HORIZONTAL_MARGINS};
      for (int id : typography) {
        test::ExpectTrue("typography settings belong to reflow books",
                         HasButton(page, id) == (fixed == 0));
      }
    }
  }
  test::ExpectEq("line-wrap keeps the existing visual storage",
      settings::PrefsButtonIndexForAction(PREFS_ACTION_MOBI_LINE_WRAP_FIX),
      PREFS_BUTTON_LIBRARY_VIEW);
  test::ExpectEq("reading direction keeps the existing visual storage",
      settings::PrefsButtonIndexForAction(PREFS_ACTION_READING_DIRECTION),
      PREFS_BUTTON_LIBRARY_VIEW);
  test::ExpectEq("page navigation keeps the existing visual storage",
      settings::PrefsButtonIndexForAction(PREFS_ACTION_GO_TO_PAGE),
      PREFS_BUTTON_TIME24H);
  test::ExpectEq("landscape control scheme borrows an off-page visual button",
      settings::PrefsButtonIndexForAction(PREFS_ACTION_CONTROL_SCHEME_LANDSCAPE),
      PREFS_BUTTON_LIBRARY_SORT);
  test::ExpectEq("portrait control scheme owns its visual button",
      settings::PrefsButtonIndexForAction(PREFS_BUTTON_CONTROL_SCHEME),
      PREFS_BUTTON_CONTROL_SCHEME);
  test::ExpectEq("invalid actions cannot index button storage",
      settings::PrefsButtonIndexForAction(-1), -1);
  settings::PrefsPageContext wide_page;
  wide_page.from_book = true; wide_page.fixed_layout = true; wide_page.page = 1;
  test::ExpectFalse("wide option hidden without panel support",
                    HasButton(wide_page, PREFS_ACTION_WIDE_TOP_SCREEN));
  wide_page.wide_top_capable = true;
  test::ExpectTrue("wide option available in fixed-layout book settings",
                   HasButton(wide_page, PREFS_ACTION_WIDE_TOP_SCREEN));
  CheckDrawablePage(wide_page);
  wide_page.fixed_layout = false;
  test::ExpectFalse("reflow books do not expose wide mode",
                    HasButton(wide_page, PREFS_ACTION_WIDE_TOP_SCREEN));
  return 0;
}
