// Drives the real reflowable reader input: links, notes, the way back and the
// bookmark keys.
#include <3ds.h>
#include <assert.h>
#include <list>
#include <memory>
#include <stdio.h>
#include <string>
#include <vector>

#include "app/app_mode.h"
#include "app/frame_input.h"
#include "app/key_map.h"
#include "reader/back_stack.h"
#include "reader/book_page_nav.h"
#include "reader/footnote_popup.h"
#include "reader/footnote_utils.h"
#include "reader/inline_link_utils.h"
#include "reader/page_repeat_utils.h"
#include "reader/reader_controls.h"
#include "settings/color_mode_cycle.h"
#include "shared/app_flow_utils.h"
#include "shared/book_ext_utils.h"
#include "shared/orientation_utils.h"

static const u32 KEY_TOUCH = 1u << 20;

void UiButtonSkin_SetColorMode(int) {}

class Text {
public:
  int color = 0;
  int GetColorMode() const { return color; }
  void SetColorMode(int v) { color = v; }
  void MarkAllScreensDirty() {}
  int LogicalWidth() const { return 240; }
};

struct Page {
  enum SelectableKind { TEXT_LINK, IMAGE };
  struct SelectableRenderEntry {
    SelectableKind kind;
    u16 href_id;
    size_t token_offset;
    u8 screen_index;
    inline_link_utils::LinkRect bounds;
  };
  std::vector<uint32_t> tokens, events;
  std::vector<SelectableRenderEntry> links;
  const std::vector<SelectableRenderEntry> &GetRenderedSelectables() const {
    return links;
  }
  const uint32_t *GetBuffer() const { return tokens.data(); }
  int GetLength() const { return (int)tokens.size(); }
  const std::vector<uint32_t> &GetSearchEvents() const { return events; }
};

class Book {
public:
  std::vector<Page> pages = std::vector<Page>(10);
  std::vector<std::string> hrefs = {""};
  std::list<u16> bookmarks;
  reader::BackStack back;
  int position = 2, focus = -1;
  u16 anchor_page = 0, doc_page = 0;
  const char *GetFileName() const { return "a.epub"; }
  bool IsFixedLayout() const { return false; }
  bool IsCbz() const { return false; }
  u16 GetPageCount() const { return (u16)pages.size(); }
  int GetPosition() const { return position; }
  void SetPosition(int page) { position = page; }
  Page *GetPage() { return &pages[position]; }
  Page *GetPage(int i) { return &pages[i]; }
  void ClearFocusedInlineLink() { focus = -1; }
  void SetFocusedInlineLinkIndex(int i) { focus = i; }
  int GetFocusedInlineLinkIndex() const { return focus; }
  size_t ReflowPageLinkCount(int i) { return pages[i].links.size(); }
  bool HasPendingReflowNavigation() const { return false; }
  bool HasPendingReflowPageRead() const { return false; }
  bool IsReflowPageReady(int) const { return true; }
  bool RequestReflowPage(int) { return true; }
  int AdvanceReflowPageCache() { return 0; }
  void CancelReflowPageRequest() {}
  int pace_resets = 0;
  void ResetReadingPaceEstimate() { ++pace_resets; }
  void ResetCbzFailureState() {}
  reader::BackStack &GetNavBackStack() { return back; }
  bool FindChapterAnchorPage(const std::string &, u16 *page) {
    *page = anchor_page;
    return anchor_page != 0;
  }
  bool FindChapterDocStartPage(const std::string &, u16 *page) {
    *page = doc_page;
    return doc_page != 0;
  }
  const std::string *GetInlineLinkHref(u16 id) { return &hrefs[id]; }
  unsigned char GetOrientation() const {
    return orientation_utils::ORIENT_TURNED_LEFT;
  }
  std::list<u16> &GetBookmarks() { return bookmarks; }
};

struct Prefs {
  bool circle_pad_page_turn = false;
  void Write() {}
  void RequestWrite() {}
};

class App;
struct ReaderImageViewerSession {
  Book *book;
  int selection;
};
struct ReaderController {
  App &app_;
  std::unique_ptr<ReaderImageViewerSession> image_viewer_;
  explicit ReaderController(App &app) : app_(app) {}
  bool ImageViewerValid() const { return image_viewer_ != nullptr; }
  void InvalidateImageViewer();
  void CloseImageViewer();
};

class App {
public:
  Text text;
  struct {
    Text *value;
    Text *get() const { return value; }
    Text *operator->() const { return value; }
    explicit operator bool() const { return value != nullptr; }
  } ts{&text};
  Book *current = nullptr;
  ReaderController *reader = nullptr;
  struct SettingsStub { void ShowSettingsView(bool) {} } settings;
  SettingsStub *settings_controller_ = &settings;
  Book *GetCurrentBook() const { return current; }
  Book *bookcurrent() const { return current; }
  void LeaveLinkFocus();
  void InvalidateImageViewer() { reader->InvalidateImageViewer(); }
  void InvalidateSearch(bool) {}
  void ShowCurrentBookView() {}
  void ShowSettingsView(bool from_book);
  std::unique_ptr<Prefs> prefs{new Prefs};
  KeyMap key = {};
  u8 colorMode = 0;
  void SetColorMode(int mode);
  bool focus_active = false, hold_armed = false, hold_consumed = false;
  uint64_t hold_started = 0;
  reader::PageRepeatState repeat;
  AppMode GetMode() const { return AppMode::Book; }
  void SetInlineLinkFocusActive(bool v) { focus_active = v; }
  bool IsInlineLinkFocusActive() const { return focus_active; }
  void SetInlineLinkHoldArmed(bool v) { hold_armed = v; }
  bool IsInlineLinkHoldArmed() const { return hold_armed; }
  void SetInlineLinkHoldConsumed(bool v) { hold_consumed = v; }
  bool IsInlineLinkHoldConsumed() const { return hold_consumed; }
  void SetInlineLinkHoldStartedAtMs(uint64_t v) { hold_started = v; }
  uint64_t GetInlineLinkHoldStartedAtMs() const { return hold_started; }
  void ResetPageRepeat() {}
  reader::PageRepeatAction ResolvePageRepeat(u32, u32, u32, u32, uint64_t,
                                             uint64_t, uint64_t) {
    return reader::PAGE_REPEAT_NONE;
  }
  void ToggleBookmark() {}
  void OpenImageViewer() {}
  void ShowLibraryView() {}
  touchPosition MapTouch(const FrameInput &) { return {}; }
};

static int g_draws = 0;
namespace page_prerender {
bool TryUse(Book *, Text *) { return false; }
void AfterNormalDraw(Book *, Text *) {}
} // namespace page_prerender
namespace book_renderer {
void DrawCurrentView(Book *, Text *) { ++g_draws; }
void ResetFixedLayoutViewportForNavigation(Book *) { assert(false); }
} // namespace book_renderer
namespace footnote_popup {
void Layout(State *, Text *, unsigned char) {}
void Scroll(State *, int) {}
void Draw(Text *, const State &) {}
void Draw(Text *, const State &, unsigned char) {}
} // namespace footnote_popup

#include "page_nav.inc"
#include "reflow_input.inc"
#include "link_focus.inc"

enum : u32 {
  GO = 1, X = 2, PAGE_NEXT = 4, MARK_NEXT = 8, MARK_PREV = 16
};

struct Reader {
  App app;
  Book book;
  ReaderController controller{app};
  ReaderControls ctrl = {};
  Reader() {
    app.current = &book;
    app.reader = &controller;
    ctrl.link_activate = GO;
    ctrl.color_cycle = X;
    ctrl.page_next = PAGE_NEXT;
    ctrl.bookmark_next = MARK_NEXT;
    ctrl.bookmark_prev = MARK_PREV;
  }
  void Press(u32 keys) {
    FrameInput input(keys, 0, false, 0, 0, 1000);
    u16 current = (u16)book.position, count = book.GetPageCount();
    reflow_input::HandleInBook(app, &book, &app.text, app.prefs.get(), input,
                               &current, &count, ctrl);
  }
  // Focus on the only link of the page shown.
  void Link(const std::string &href, const char *label) {
    book.hrefs.push_back(href);
    Page &page = book.pages[book.position];
    page.tokens.assign(label, label + strlen(label));
    page.links = {{Page::TEXT_LINK, 1, 0, 0, {0, 0, 10, 10}}};
    book.focus = 0;
    app.focus_active = true;
  }
};

static void ExpectAt(Reader &r, int page, unsigned back) {
  if (r.book.position != page || r.book.back.Size() != back) {
    fprintf(stderr, "expected page %d with %u to go back, got %d with %u\n",
            page, back, r.book.position, r.book.back.Size());
    assert(false);
  }
}

static void FollowLinkAndReturn() {
  Reader r;
  r.book.doc_page = 6;
  r.Link("ch2.html", "chapter two");
  g_draws = 0;
  r.Press(GO);
  ExpectAt(r, 6, 1);
  assert(!r.app.focus_active && r.book.focus == -1 && g_draws == 1);
  r.Press(X);
  ExpectAt(r, 2, 0);
  assert(r.app.text.color == 0);
  r.Press(X); // nothing to return to: X cycles the colours
  ExpectAt(r, 2, 0);
  assert(r.app.text.color == 1);
}

static void OpenNoteGoToItAndReturn() {
  Reader r;
  r.book.anchor_page = 7;
  const char *note = "1 The note.";
  r.book.pages[7].tokens.assign(note, note + strlen(note));
  r.Link(footnote_utils::MarkNoteHref("n.html#n1"), "1");
  r.Press(GO); // popup: the page does not move
  ExpectAt(r, 2, 0);
  assert(r.app.focus_active);
  r.Press(GO); // go to the note
  ExpectAt(r, 7, 1);
  assert(!r.app.focus_active && r.book.focus == -1);
  r.Press(X);
  ExpectAt(r, 2, 0);
}

static void TurningPagesAndBookmarks(unsigned bookmark_back) {
  Reader r;
  r.book.bookmarks = {1, 5};
  r.Press(PAGE_NEXT);
  ExpectAt(r, 3, 0);
  g_draws = 0;
  r.Press(MARK_NEXT);
  ExpectAt(r, 5, bookmark_back);
  assert(g_draws == 1);
  r.Press(MARK_PREV);
  ExpectAt(r, 1, 2 * bookmark_back);
}

// A picture was selected and opened; the viewer is now showing it.
static void OpenViewer(Reader &r) {
  r.book.focus = 0;
  r.app.focus_active = true;
  r.controller.image_viewer_.reset(new ReaderImageViewerSession{&r.book, 0});
}

static void BackFromViewerKeepsThePicture() {
  Reader r;
  OpenViewer(r);
  r.controller.CloseImageViewer();
  assert(r.app.focus_active && r.book.focus == 0);
}

// SELECT in the viewer is CloseImageViewer followed by the settings.
static void SettingsFromViewerLeaveLinkSelection() {
  Reader r;
  OpenViewer(r);
  r.controller.CloseImageViewer();
  r.app.ShowSettingsView(true);
  // A new letter size picked here must not show a link marked.
  assert(!r.app.focus_active && r.book.focus == -1);
  // Index, bookmarks and "go to page" end in a jump: the page keys still turn.
  assert(book_nav::Jump(&r.book, 5, true));
  r.Press(PAGE_NEXT);
  assert(r.book.position == 6);
}

// A jump is not reading, even to the next page; a page turn is.
static void OnlyTurnsCountForTheReadingPace() {
  Reader r;
  r.Press(PAGE_NEXT);
  assert(r.book.position == 3 && r.book.pace_resets == 0);
  assert(book_nav::Jump(&r.book, 4, false));
  assert(r.book.pace_resets == 1);
  // The page already shown is not a move.
  assert(book_nav::Jump(&r.book, 4, false));
  assert(r.book.pace_resets == 1);
}

int main() {
  OnlyTurnsCountForTheReadingPace();
  BackFromViewerKeepsThePicture();
  SettingsFromViewerLeaveLinkSelection();
  FollowLinkAndReturn();
  OpenNoteGoToItAndReturn();
  TurningPagesAndBookmarks(1);
  puts("PASS: links, notes, return and bookmark keys");
}
