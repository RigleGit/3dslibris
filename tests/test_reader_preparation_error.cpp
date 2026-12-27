#include "formats/common/book_error.h"
#include "reader/deferred_relayout_utils.h"

#include <cassert>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <list>

typedef uint64_t u64;
typedef uint8_t u8;
static u64 osGetTime() {
  return 1000;
}
#define DBG_LOGF(...) ((void)0)
enum class AppMode { Opening, Browser };
struct FrameInput {
  unsigned keys_down = 0;
  u64 timestamp_ms = 1000;
};
struct Book {
  unsigned pages = 0, revision = 0;
  int position = -1;
  // Frames the remapped page still needs from the cache, or a read failure.
  int pending_reads = 0;
  bool read_fails = false;
  std::list<int> bookmarks;
  bool HasPendingReflowNavigation() { return pending_reads > 0; }
  int AdvanceReflowPageCache() {
    if (read_fails) return -1;
    return --pending_reads > 0 ? 1 : 0;
  }
  void SetLayoutRevision(unsigned value) { revision = value; }
  unsigned GetPageCount() { return pages; }
  void SetPosition(int value) { position = value; }
};
static unsigned steps = 0, cancellations = 0, destructions = 0;
struct ReflowPreparation {
  enum Result { Pending, Complete, Cancelled, Failed, NoMemory, IoError, Paused };
  Result result = Pending, outcome = NoMemory;
  ~ReflowPreparation() {
    ++destructions;
  }
  Result GetResult() const {
    return result;
  }
  Result Step() {
    ++steps;
    return result = outcome;
  }
  void Cancel() {
    ++cancellations;
  }
  const char *Label() const {
    return "test preparation failure";
  }
  unsigned Progress() const {
    return 0;
  }
  unsigned Total() const {
    return 0;
  }
  void NoteFrame(unsigned long long, unsigned) {}
  void NoteSplash(unsigned) {}
  unsigned FrameBudgetMs() const {
    return 30;
  }
  bool persistence_failed = false;
  bool PersistenceFailed() const { return persistence_failed; }
};
struct App {
  struct {
    unsigned b = 1, start = 2, a = 4;
  } key;
  AppMode mode = AppMode::Opening;
  Book *current = nullptr;
  Book *GetCurrentBook() { return current; }
  bool abort_work = false, browser_dirty = false;
  unsigned resets = 0;
  std::vector<std::string> displays;
  bool ShouldAbortWork() {
    return abort_work;
  }
  void SetCurrentBook(Book *book) {
    current = book;
  }
  unsigned session = 0;
  void SetCurrentBookSessionId(unsigned value) { session = value; }
  void SetMode(AppMode next) {
    mode = next;
  }
  void SetBrowserDirty(bool dirty) {
    browser_dirty = dirty;
  }
  bool needs_relayout = false;
  std::list<int> old_bookmarks;
  bool IsOpeningRepeatingSettingsRow() { return false; }
  void SetOpeningRepeatsSettingsRow(bool) {}
  unsigned GetLayoutRevision() { return 7; }
  bool IsOpeningNeedsRelayout() { return needs_relayout; }
  int GetOpeningOldPageCount() { return 80; }
  int GetOpeningOldPosition() { return 40; }
  unsigned GetOpeningSessionId() { return 9; }
  std::list<int> &MutableOpeningOldBookmarks() { return old_bookmarks; }
};
static void ApplyRemappedBookmarks(Book *book, const std::list<int> &marks) {
  book->bookmarks = marks;
}
static unsigned cleared_states = 0, opens = 0;
static void ClearSavedRelayoutState(const Book *) { ++cleared_states; }
static void ResetOpeningState(App *app) {
  ++app->resets;
}
static void DrawOpeningSplashImpl(App *app, unsigned, unsigned,
                                  const char *label, bool = true) {
  app->displays.push_back(label);
}
static unsigned failed_closes = 0;
static void CloseFailedOpenBook(App *, Book *, unsigned, const char *) {
  ++failed_closes;
}
struct ReaderController {
  App &app_;
  std::unique_ptr<ReflowPreparation> preparation_{
      new ReflowPreparation};
  Book *cache_preparing_;
  std::string cache_label_;
  u64 cache_draw_ms_ = 0;
  u64 cache_top_ms_ = 0;
  ReaderController(App &app, Book &book) : app_(app), cache_preparing_(&book) {}
  bool AdvanceCachePreparation(const FrameInput &);
  u8 FailOpen(Book *, unsigned, u8, const char *);
  void OpenBook() {
    // The finished book is handed over as current, with nothing left pending.
    assert(app_.current == cache_preparing_hint && !preparation_ &&
           !cache_preparing_ && app_.mode == AppMode::Browser);
    ++opens;
  }
  Book *cache_preparing_hint = nullptr;
};
#include "back_to_library.inc"
#include "fail_open.inc"
#include "preparation_error_owner.inc"

int main() {
  // Both user cancellation and a cancelled worker result must release the
  // preparation and return to the browser without running another step.
  for (unsigned reason : {1u, 2u, 0u}) {
    steps = cancellations = destructions = 0;
    App app;
    Book book;
    ReaderController reader(app, book);
    app.current = &book;
    reader.preparation_->outcome = ReflowPreparation::Cancelled;
    FrameInput input;
    input.keys_down = reason;
    assert(reader.AdvanceCachePreparation(input));
    assert(steps == (reason ? 0u : 1u));
    assert(cancellations == 1 && destructions == 1);
    assert(!app.current && !reader.preparation_ && !reader.cache_preparing_);
    assert(app.mode == AppMode::Browser && app.browser_dirty && app.resets == 1);
    assert(!reader.AdvanceCachePreparation({}));
  }
  // A paused preparation survives an applet interruption and can resume.
  {
    steps = cancellations = destructions = 0;
    App app;
    Book book;
    ReaderController reader(app, book);
    app.current = &book;
    reader.preparation_->outcome = ReflowPreparation::Paused;
    assert(reader.AdvanceCachePreparation({}));
    assert(steps == 1 && !cancellations && !destructions);
    assert(app.current == &book && reader.preparation_ && reader.cache_preparing_ == &book);
    app.abort_work = true;
    assert(reader.AdvanceCachePreparation({}));
    assert(steps == 1);
    app.abort_work = false;
    reader.preparation_->outcome = ReflowPreparation::Cancelled;
    assert(reader.AdvanceCachePreparation({}));
    assert(steps == 2 && cancellations == 1 && destructions == 1);
    assert(app.mode == AppMode::Browser && !app.current);
  }
  for (auto failure :
       {ReflowPreparation::NoMemory, ReflowPreparation::IoError,
        ReflowPreparation::Failed}) {
    for (unsigned back : {1u, 2u}) {
      steps = cancellations = destructions = 0;
      App app;
      Book book;
      ReaderController reader(app, book);
      app.current = &book;
      reader.preparation_->outcome = failure;
      assert(reader.AdvanceCachePreparation({}));
      assert(app.mode == AppMode::Opening && !app.browser_dirty && !app.resets);
      assert(cancellations == 1 && destructions == 1);
      assert(!app.current);
      assert(app.displays.back().find("test preparation failure") !=
             std::string::npos);
      assert(app.displays.back().find("B:") != std::string::npos);
      FrameInput idle;
      idle.timestamp_ms = 2000;
      assert(reader.AdvanceCachePreparation(idle));
      assert(steps == 1 && app.mode == AppMode::Opening);
      app.abort_work = true;
      assert(reader.AdvanceCachePreparation(idle));
      app.abort_work = false;
      idle.keys_down = back;
      assert(reader.AdvanceCachePreparation(idle));
      assert(app.mode == AppMode::Browser && app.browser_dirty &&
             app.resets == 1);
      assert(!reader.cache_preparing_ && !reader.preparation_);
    }
  }
  // Formats opened in one go (ODT, TXT, PDF, comics) show their error too, and
  // wait for B/START; a cancelled opening goes straight back.
  for (u8 err : {BOOK_ERR_CORRUPT, (u8)1, BOOK_ERR_CANCELLED}) {
    failed_closes = 0;
    App app;
    Book book;
    ReaderController reader(app, book);
    reader.preparation_.reset();
    reader.cache_preparing_ = nullptr;
    app.mode = AppMode::Browser;
    app.current = &book;
    assert(reader.FailOpen(&book, 7, err, "test") == err);
    assert(failed_closes == 1 && !app.current);
    if (err == BOOK_ERR_CANCELLED) {
      assert(app.mode == AppMode::Browser && app.displays.empty());
      continue;
    }
    assert(app.mode == AppMode::Opening);
    assert(app.displays.back() == (err == BOOK_ERR_CORRUPT
                                       ? "error: corrupt or empty book; B: back"
                                       : "error (1); B: back"));
    assert(reader.AdvanceCachePreparation({}));
    assert(app.mode == AppMode::Opening);
    FrameInput back;
    back.keys_down = 1;
    assert(reader.AdvanceCachePreparation(back));
    assert(app.mode == AppMode::Browser && app.browser_dirty);
  }
  // A finished preparation hands the book to OpenBook. A relayout first moves
  // the position and bookmarks to the new page count.
  for (bool relayout : {false, true}) {
    for (int reads : {0, 3}) {
      if (!relayout && reads)
        continue;
      cancellations = destructions = opens = cleared_states = 0;
      App app;
      Book book;
      book.pages = 120;
      book.pending_reads = reads;
      app.needs_relayout = relayout;
      app.old_bookmarks = {10, 60};
      ReaderController reader(app, book);
      reader.cache_preparing_hint = &book;
      reader.preparation_->outcome = ReflowPreparation::Complete;
      // While the new page is being read the opening screen stays.
      for (int frame = 1; frame < reads; ++frame) {
        assert(reader.AdvanceCachePreparation({}));
        assert(!opens && !cleared_states && !app.current && reader.preparation_);
      }
      assert(reader.AdvanceCachePreparation({}));
      assert(opens == 1 && cleared_states == 1 && destructions == 1);
      assert(!cancellations && app.resets == 1);
      assert(app.current == &book && app.session == 9 && book.revision == 7);
      assert(book.position == (relayout ? 60 : -1));
      assert(book.bookmarks ==
             (relayout ? std::list<int>({15, 90}) : std::list<int>()));
    }
  }
  // An unsaved cache waits for A before the book is opened.
  {
    opens = 0;
    App app;
    Book book;
    ReaderController reader(app, book);
    reader.cache_preparing_hint = &book;
    reader.preparation_->outcome = ReflowPreparation::Complete;
    reader.preparation_->persistence_failed = true;
    assert(reader.AdvanceCachePreparation({}));
    assert(!opens && reader.preparation_ && app.mode == AppMode::Opening);
    FrameInput accept;
    accept.keys_down = app.key.a;
    assert(reader.AdvanceCachePreparation(accept));
    assert(opens == 1 && app.current == &book);
  }
  // The remapped page cannot be read: the error stays on screen.
  {
    opens = cleared_states = 0;
    App app;
    Book book;
    book.pages = 120;
    book.pending_reads = 1;
    book.read_fails = true;
    app.needs_relayout = true;
    ReaderController reader(app, book);
    reader.preparation_->outcome = ReflowPreparation::Complete;
    assert(reader.AdvanceCachePreparation({}));
    assert(!opens && !cleared_states && !reader.preparation_ && !app.current);
    assert(reader.cache_label_ == "Page cache read failed; B: back");
  }
  puts("PASS: a finished preparation remaps and opens the book");
  puts("PASS: opening errors release resources, stay visible and wait for "
       "B/START");
}
