#include "reader/reader_layout_state.h"
#include "reader/reader_control_scheme.h"
#include "reader/back_stack.h"
#include "reader/deferred_relayout_utils.h"
#include "settings/prefs.h"
#include "settings/prefs_file_utils.h"
#include "shared/orientation_utils.h"
#include "shared/book_ext_utils.h"
#include "expat.h"
#include "formats/common/book_error.h"
#include "formats/common/xml_parse_utils.h"
#include "library/browser_view_utils.h"
#include "settings/prefs_style_value_utils.h"
#include "settings/screen_idle_prefs_utils.h"
#include "settings/prefs_action_utils.h"
#include "settings/prefs_button_ids.h"
using settings::ClampLineSpacingSetting;
#include "shared/utf8_utils.h"
#include "ui/text_limits.h"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <list>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <vector>
#include <sys/param.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint64_t u64;
#include "shared/text_token_constants.h"
#define DBG_LOG(...) ((void)0)
#define DBG_LOGF(...) ((void)0)
static uint64_t now_ms=1000;
uint64_t osGetTime() { return now_ms; }
namespace paths {
static std::string prefs_path;
std::string GetPrefsFile() { return prefs_path; }
std::string GetPrefsTempFile() { return prefs_path + ".tmp"; }
std::string GetPrefsSpareFile() { return prefs_path + ".old"; }
std::string GetPrefsBackupFile() { return prefs_path + ".bak"; }
std::string GetPrefsCorruptFile() { return prefs_path + ".corrupt"; }
std::string GetPrefsBackupCorruptFile() { return prefs_path + ".bak.corrupt"; }
}
struct Text {
  struct { int top=0, left=0, bottom=0, right=0; } margin;
  int linespacing=0;
  int GetColorMode() const { return 0; }
  void SetColorMode(int) {}
  void MarkAllScreensDirty() {}
  bool SetTopScreenWideMode(bool) { return false; }
  int GetPixelSize() const { return 12; }
  void SetPixelSize(u8) {}
  std::string GetFontFile(int) const { return ""; }
  void SetFontFile(char *, u8) {}
  std::string GetFallbackFontFile(int) const { return ""; }
  void SetFallbackFontFile(int, const char *) {}
  void ClearFallbackFonts() {}
  void AutoLoadFallbackFonts() {}
  void SetFontDir(const std::string &) {}
};

// Pages per book at each letter size; 0 means the parse fails.
static std::map<std::string, std::map<int, int>> page_counts;
static int font_size_now = 12;

struct Book {
  std::string folder, filename;
  format_t format=FORMAT_UNDEF;
  int pages=0, position=0, layout_pages=0;
  unsigned revision=0, session=0;
  bool fixed=false, wrap=false, parsed_wrap=false;
  reader::BackStack back;
  uint32_t last_opened=0;
  int FontSize=-1, LineSpacing=-1, ParagraphSpacing=-1;
  int PublisherTextIndent=-1, PublisherBlockMargins=-1, PublisherHorizontalMargins=-1, TextAlign=-1;
  std::list<u16> bookmarks;
  std::string hyphenation;
  std::vector<int> chapters{1};
  const std::vector<int> &GetChapters() const { return chapters; }
  bool SupportsBookmarks() const { return true; }
  bool IsFixedLayout() const { return fixed; }
  Book(const char *name) : folder("f"), filename(name) {
    if (filename.find(".epub") != std::string::npos) format=FORMAT_EPUB;
    fixed = filename.find(".cbz") != std::string::npos;
  }
  int PagesNow() const { return page_counts[filename][fixed ? 12 : font_size_now]; }
  int GetPageCount() const { return pages; }
  int GetPosition() const { return position; }
  // Same clamping as Book::SetPosition.
  void SetPosition(int value) {
    position = value < 0 ? 0 : (pages && value >= pages ? pages - 1 : value);
  }
  int GetLayoutPageCount() const { return layout_pages; }
  void SetLayoutPageCount(int value) { layout_pages=value; }
  bool UsesTextLayoutSettings() const { return !fixed; }
  bool IsCbz() const { return false; }
  void ResetCbzFailureState() {}
  void ResetCbzTransientViewState() {}
  // Book::Close keeps the position and the bookmarks.
  void Close() { pages=0; }
  bool IsBrowserFolder() const { return false; }
  bool IsOpenAbortRequested() const { return false; }
  bool HasPendingReflowNavigation() const { return false; }
  int AdvanceReflowPageCache() { return 0; }
  void SetOpenSessionId(unsigned value) { session=value; }
  // Same as Book: the history goes when the revision changes.
  void SetLayoutRevision(unsigned value) {
    if (revision != value) back.Clear();
    revision=value;
  }
  reader::BackStack &GetNavBackStack() { return back; }
  bool GetMobiLineWrapFix() const { return wrap; }
  void SetMobiLineWrapFix(bool value) { wrap=value; }
#define STYLE_STORAGE(name) \
  int GetStyle##name##Override() const { return name; } \
  void SetStyle##name##Override(int value) { name=value; }
  STYLE_STORAGE(FontSize)
  STYLE_STORAGE(LineSpacing)
  STYLE_STORAGE(ParagraphSpacing)
  STYLE_STORAGE(PublisherTextIndent)
  STYLE_STORAGE(PublisherBlockMargins)
  STYLE_STORAGE(PublisherHorizontalMargins)
  STYLE_STORAGE(TextAlign)
#undef STYLE_STORAGE
  const std::string &GetHyphenationOverride() const { return hyphenation; }
  void SetHyphenationOverride(const std::string &value) { hyphenation=value; }
  uint32_t GetLastOpenedTime() const { return last_opened; }
  void SetLastOpenedTime(uint32_t value) { last_opened=value; }
  std::list<u16> &GetBookmarks() { return bookmarks; }
  const std::list<u16> &GetBookmarks() const { return bookmarks; }
  const char *GetFolderName() const { return folder.c_str(); }
  const char *GetFileName() const { return filename.c_str(); }
  const char *GetTitle() const { return filename.c_str(); }
};

enum class AppMode { Browser, Book, Opening, Prefs, PrefsFont };
struct FrameInput { unsigned keys_down=0; u64 timestamp_ms=1000; };
struct App {
  std::unique_ptr<Text> ts{new Text};
  std::unique_ptr<Prefs> prefs;
  unsigned char portrait_orientation=0, render_orientation=0;
  bool landscape=false, abort_work=false;
  reader::ReaderLayoutState reader_layout;
  int colorMode=0, reopen=0;
  void SetColorMode(int mode);
  std::string fontdir, bookdir;
  std::vector<Book *> books;
  Book *current=nullptr, *selected=nullptr;
  AppMode mode=AppMode::Browser;
  unsigned revision=0, sessions=0, current_session=0;
  struct { unsigned b=1, start=2, a=4; } key;
  struct { bool needs=false; int pages=0, position=0; unsigned session=0; std::list<int> marks; } opening;
  int BookCount() const { return (int)books.size(); }
  Book *GetCurrentBook() const { return current; }
  void SetCurrentBook(Book *book) { current=book; }
  Book *GetSelectedBook() const { return selected; }
  void SetSelectedBook(Book *book) { selected=book; }
  void SelectBookAndShowPage(Book *book) { selected=book; }
  Book *RestoreSavedBookSelection(const char *, const char *file) {
    for (Book *book : books) if (book->filename == file) return book;
    return nullptr;
  }
  static App *GetInstance() { return nullptr; }
  int writes=0;
  void PersistPrefs() { ++writes; assert(prefs->Write() == 0); }
  bool ShouldAbortWork() const { return abort_work; }
  bool BookNeedsRelayout(Book *book) const {
    return book->UsesTextLayoutSettings() && book->pages > 0 &&
           (book->revision != revision || book->wrap != book->parsed_wrap);
  }
  unsigned AllocateBookSessionId() { return ++sessions; }
  unsigned GetCurrentBookSessionId() const { return current_session; }
  void SetCurrentBookSessionId(unsigned value) { current_session=value; }
  unsigned GetLayoutRevision() const { return revision; }
  AppMode GetMode() const { return mode; }
  void SetMode(AppMode value) { mode=value; }
  void ShowCurrentBookView() { mode=AppMode::Book; }
  void RequestStatusRedraw() {}
  void SetPrefsLayoutNoticePending(bool) {}
  // Settings rows.
  struct SettingsController *settings=nullptr;
  struct ReaderController *reader=nullptr;
  bool from_book=false, repeats_row=false;
  int row=0, shown_pages=0, shown_first_mark=0;
  std::vector<std::string> shown;
  void Show(const char *screen) {
    shown.push_back(screen);
    shown_pages=current->GetPageCount();
    shown_first_mark=current->bookmarks.empty() ? 0 : current->bookmarks.front();
  }
  bool IsBookSettingsContext() const { return from_book; }
  int GetPrefsSelectedIndex() const { return row; }
  void PrefsHandlePress();
  void ReturnFromPrefs();
  void ReopenAndRepeatSettingsRow();
  void RepeatSettingsRow();
  bool IsOpeningRepeatingSettingsRow() const { return repeats_row; }
  void SetOpeningRepeatsSettingsRow(bool value) { repeats_row=value; }
  u8 OpenBook();
  void ShowSettingsView(bool book) { assert(mode == AppMode::Prefs); from_book=book; }
  void ShowLibraryView() { mode=AppMode::Browser; }
  void ShowChaptersView() { Show("index"); }
  void ShowBookmarksView() { Show("bookmarks"); }
  void OpenSearch() { Show("search"); }
  void OpenLibrarySearch() {}
  void OpenLibraryPreload() {}
  void OpenStats() {}
  void ShowBookInfoView() {}
  void ShowFontView(AppMode) {}
  void MarkPrefsDirty() {}
  void SetBrowserDirty(bool) {}
  void PrintStatus(const char *) {}
  void PauseBrowserJobs() {}
  bool IsNew3dsDevice() const { return true; }
  void ApplyRenderOrientation(unsigned char) {}
  void SetOpeningPending(bool) {}
  void SetOpeningBook(Book *) {}
  void SetOpeningSessionId(unsigned value) { opening.session=value; }
  void SetOpeningNeedsRelayout(bool value) { opening.needs=value; }
  void SetOpeningOldPageCount(int value) { opening.pages=value; }
  void SetOpeningOldPosition(int value) { opening.position=value; }
  std::list<int> &MutableOpeningOldBookmarks() { return opening.marks; }
  unsigned GetOpeningSessionId() const { return opening.session; }
  bool IsOpeningNeedsRelayout() const { return opening.needs; }
  int GetOpeningOldPageCount() const { return opening.pages; }
  int GetOpeningOldPosition() const { return opening.position; }
};
static void UiButtonSkin_SetColorMode(int) {}
struct parsedata_t { Prefs *prefs=nullptr; Text *ts=nullptr; App *reporter=nullptr; Book *book=nullptr; };
static void parse_init(parsedata_t *data) { *data=parsedata_t(); }
namespace xml { namespace book {
int unknown(void *, const XML_Char *, XML_Encoding *) { return XML_STATUS_ERROR; }
} }
#include "shared/sd_space_monitor.h"
#define PARSEBUFSIZE (1024 * 64)
#define RECENT_BOOKS_TRACE 0
namespace font_config_utils { const char *FontPrefAttrForStyle(u8); bool StyleFromFontPrefAttr(const char *, u8 *); }
#include "prefs_read.inc"
#include "prefs.inc"

// Page by page preparation: half of the pages, then all of them. Like the
// cache reader, finishing moves a position past the end to the last page.
struct ReflowPreparation {
  enum Result { Pending, Complete, Cancelled, Failed, NoMemory, IoError, Paused };
  Book *book=nullptr;
  int steps=0;
  bool fail=false;
  bool Begin(Book *value, const std::string &, size_t, bool) { book=value; return true; }
  Result Step() {
    const int total=book->PagesNow();
    if (!total) return Failed;
    if (++steps == 1) { book->pages=total/2; return Pending; }
    book->pages=total;
    book->parsed_wrap=book->wrap;
    book->SetPosition(book->position);
    return Complete;
  }
  void Cancel() { book->Close(); }
  const char *Label() const { return "preparing"; }
  unsigned Progress() const { return 0; }
  unsigned Total() const { return 0; }
  void NoteFrame(unsigned long long, unsigned) {}
  void NoteSplash(unsigned) {}
  unsigned FrameBudgetMs() const { return 0; }
  bool PersistenceFailed() const { return false; }
};

struct ReaderController {
  App &app_;
  std::unique_ptr<ReflowPreparation> preparation_;
  Book *cache_preparing_=nullptr, *progress_autosave_book_=nullptr;
  std::string cache_label_;
  u64 cache_draw_ms_=0, cache_top_ms_=0, last_progress_persist_ms_=0;
  bool progress_autosave_dirty_=false;
  int progress_saved_position_=0;
  explicit ReaderController(App &app) : app_(app) {}
  u8 OpenBook();
  u8 FailOpen(Book *, unsigned, u8, const char *);
  bool AdvanceCachePreparation(const FrameInput &);
  void TryPersistProgress(Book *, bool);
  void ResetProgressAutosave(Book *);
  bool HasUnsavedPosition(Book *) const;
  void InvalidateImageViewer() {}
  void InvalidateSearch(bool) {}
};
namespace book_parser {
static int Open(Book *book) {
  book->pages=book->PagesNow();
  book->parsed_wrap=book->wrap;
  if (!book->pages) return BOOK_ERR_CORRUPT;
  book->SetPosition(book->position);
  return 0;
}
}
namespace book_nav { static void DrawPage(Book *, Text *) {} }
namespace book_renderer {
static void DrawCurrentView(Book *, Text *) {}
static void ResetFixedLayoutViewportForNavigation(Book *) {}
}
namespace boot_trace { static void Boot(const char *) {} }
namespace debug_runtime { static bool DisableReflowPageResidency() { return false; } }
namespace epub_relayout_memo { static void Clear() {} }
static const u64 kProgressAutosaveIntervalMs=120000;
namespace reader_internal {
struct OpenBookRelayoutState {
  bool needs_relayout;
  int old_page_count;
  int old_position;
  std::list<int> old_bookmarks;
};
static const char *SafeBookName(Book *) { return ""; }
static void ResetBookRenderState(App *, bool, const char *) {}
static void DrawOpeningSplash(App *) {}
static void DrawOpeningSplashImpl(App *, unsigned, unsigned, const char *, bool = true) {}
static void LeaveSettingsBeforeOpen(App *app) { app->mode=AppMode::Browser; }
static void EnsureBookMode(App *app, const char *) { app->mode=AppMode::Book; }
static bool ShouldCloseCurrentBookForSwitch(Book *current, Book *next) {
  return current && current != next;
}
}
static void ApplyEffectiveTextLayoutSettings(App *, Book *) {}
#include "reader.inc"

static void WriteXml(const std::string &xml) {
  FILE *f=fopen(paths::GetPrefsFile().c_str(), "wb"); assert(f);
  assert(fwrite(xml.data(), 1, xml.size(), f) == xml.size() && fclose(f) == 0);
}
static std::string ReadCurrent() {
  FILE *f=fopen(paths::GetPrefsFile().c_str(), "rb"); assert(f);
  std::string out; char buffer[256]; size_t n;
  while ((n=fread(buffer, 1, sizeof(buffer), f)) != 0) out.append(buffer, n);
  assert(fclose(f) == 0); return out;
}
// What the file holds for one book: "page/pages:bookmark,bookmark".
static std::string Saved(const char *file) {
  const std::string xml=ReadCurrent();
  const size_t at=xml.find(std::string("<book file=\"") + file + "\"");
  assert(at != std::string::npos);
  const std::string record=xml.substr(at, xml.find("</book>", at) - at);
  const std::string head=record.substr(0, record.find('>'));
  auto value=[](const std::string &text, const char *name) {
    const std::string key=std::string(" ") + name + "=\"";
    const size_t found=text.find(key);
    if (found == std::string::npos) return std::string("-");
    const size_t begin=found + key.size();
    return text.substr(begin, text.find('"', begin) - begin);
  };
  std::string out=value(head, "page") + "/" + value(head, "pages") + ":";
  for (size_t mark=record.find("<bookmark "); mark != std::string::npos;
       mark=record.find("<bookmark ", mark + 1))
    out += value(record.substr(mark, record.find("/>", mark) - mark), "page") + ",";
  return out;
}
static void Expect(const char *file, const char *want) {
  const std::string got=Saved(file);
  if (got != want) {
    fprintf(stderr, "%s: saved %s, expected %s\n", file, got.c_str(), want);
    assert(false);
  }
}

// One start of the app over the current preferences file.
struct Session {
  App app;
  Book a{"a.txt"}, b{"b.txt"}, e{"e.epub"}, c{"c.cbz"};
  ReaderController reader{app};
  Session() {
    app.prefs.reset(new Prefs(&app));
    assert(app.prefs->Read() == 0);
    app.reader=&reader;
    app.books={&a, &b, &e, &c};
    for (Book *book : app.books) app.prefs->ApplySavedBookState(book);
    app.prefs->ApplyPendingCurrentBookRestore();
  }
  u8 Open(Book &book) {
    app.selected=&book;
    app.mode=AppMode::Browser;
    u8 err=reader.OpenBook();
    for (int frame=0; !err && app.mode == AppMode::Opening && frame < 5; ++frame)
      reader.AdvanceCachePreparation({});
    return err;
  }
  void SetLetterSize(int size) {
    font_size_now=size;
    app.revision++;
  }
  void Exit() { app.PersistPrefs(); }
};
static void Start(const std::string &books) {
  remove(paths::GetPrefsBackupFile().c_str());
  WriteXml("<dslibris><books>" + books + "</books></dslibris>");
  font_size_now=12;
}
static std::string Entry(const char *file, const char *attrs,
                         const char *marks="") {
  return std::string("<book file=\"") + file + "\" folder=\"f\" " + attrs + ">" +
         marks + "</book>";
}
#define MARKS "<bookmark page=\"11\"/><bookmark page=\"61\"/>"

// A half way with bookmarks, B opened, letter size changed, back to A.
static void TestOtherBookOpenThenBigger(const char *name) {
  Start(Entry(name, "page=\"41\"", MARKS));
  Session s;
  Book &book=std::string(name) == "a.txt" ? s.a : s.e;
  assert(s.Open(book) == 0);
  // Old file without a total: same place as before, and now it has one.
  assert(book.position == 40);
  Expect(name, "41/80:11,61,");
  assert(s.Open(s.b) == 0);
  s.SetLetterSize(16);
  assert(s.Open(book) == 0);
  assert(book.position == 60);
  Expect(name, "61/120:16,91,");
  // Opening again without changes moves nothing.
  for (int i=0; i<3; ++i) {
    assert(s.Open(s.b) == 0 && s.Open(book) == 0);
    Expect(name, "61/120:16,91,");
  }
}
static void TestAcrossRestart(const char *name) {
  Start(Entry(name, "page=\"41\" pages=\"80\"", MARKS));
  {
    // Settings changed several times with the book closed: nothing adds up.
    Session s;
    s.SetLetterSize(16); s.SetLetterSize(8); s.SetLetterSize(16);
    s.Exit();
    Expect(name, "41/80:11,61,");
    assert(s.Open(s.b) == 0);
    Expect(name, "41/80:11,61,");
  }
  Session next; // the letter size stays
  Book &book=std::string(name) == "a.txt" ? next.a : next.e;
  assert(next.Open(book) == 0);
  assert(book.position == 60);
  Expect(name, "61/120:16,91,");
}
// The open book is laid out again after a settings change.
static void TestOpenBookRelayout() {
  Start(Entry("a.txt", "page=\"41\" pages=\"80\"", MARKS));
  Session s;
  assert(s.Open(s.a) == 0);
  s.a.SetPosition(70);
  s.reader.progress_autosave_dirty_=true;
  s.reader.progress_autosave_book_=&s.a;
  s.SetLetterSize(16);
  assert(s.Open(s.a) == 0);
  Expect("a.txt", "106/120:16,91,");
}
// A jump from a menu marks nothing: the reader has to see that the page moved.
static void TestUnmarkedJump(const char *name) {
  Start(Entry(name, "page=\"41\" pages=\"80\"", MARKS));
  Session s;
  Book &book=std::string(name) == "a.txt" ? s.a : s.e;
  assert(s.Open(book) == 0);
  int writes=s.app.writes;
  book.SetPosition(70);
  // One write once the autosave interval has passed, not one per frame.
  for (int frame=0; frame<3; ++frame) s.reader.TryPersistProgress(&book, false);
  assert(s.app.writes == writes);
  now_ms+=kProgressAutosaveIntervalMs;
  for (int frame=0; frame<3; ++frame) s.reader.TryPersistProgress(&book, false);
  assert(s.app.writes == writes + 1);
  Expect(name, "71/80:11,61,");
  now_ms+=kProgressAutosaveIntervalMs;
  s.reader.TryPersistProgress(&book, false);
  assert(s.app.writes == writes + 1);
  // Saved before a relayout drops the pages, inside the interval too.
  book.SetPosition(50);
  const bool epub=book.format == FORMAT_EPUB;
  s.SetLetterSize(epub ? 16 : 10); // size 10: the parse fails
  s.app.selected=&book;
  s.app.mode=AppMode::Browser;
  s.reader.OpenBook();
  if (epub) {
    FrameInput cancel;
    cancel.keys_down=s.app.key.b;
    s.reader.AdvanceCachePreparation(cancel);
  }
  // A closed book is never saved from its position.
  writes=s.app.writes;
  book.SetPosition(3);
  now_ms+=kProgressAutosaveIntervalMs;
  s.reader.TryPersistProgress(&book, false);
  assert(s.app.writes == writes);
  book.SetPosition(50);
  s.Exit();
  Expect(name, "51/80:11,61,");
}
// The MOBI line wrap fix lays the book out again at the same layout revision.
static void TestBackHistoryAcrossWrapFix(const char *name) {
  Start(Entry(name, "page=\"41\" pages=\"80\""));
  Session s;
  Book &book=std::string(name) == "a.txt" ? s.a : s.e;
  assert(s.Open(book) == 0);
  book.back.Push(12);
  // Toggled twice: nothing is laid out again and the way back stays.
  book.wrap=!book.wrap;
  book.wrap=!book.wrap;
  assert(s.Open(book) == 0);
  assert(book.back.Size() == 1);
  book.wrap=true;
  assert(s.Open(book) == 0);
  assert(book.pages == 80 && book.parsed_wrap);
  assert(book.back.Empty());
}
#include "settings_row_cases.h"
static void TestShrinkAndEnds() {
  Start(Entry("a.txt", "page=\"80\" pages=\"80\"",
              "<bookmark page=\"1\"/><bookmark page=\"3\"/><bookmark page=\"4\"/><bookmark page=\"80\"/>") +
        Entry("b.txt", "page=\"1\" pages=\"80\""));
  Session s;
  s.SetLetterSize(8);
  assert(s.Open(s.a) == 0);
  // 80 pages into 40: pages 3 and 4 fall on the same new page.
  Expect("a.txt", "40/40:1,2,40,");
  assert(s.Open(s.b) == 0);
  Expect("b.txt", "1/40:");
}
static void TestDamagedTotals() {
  const char *bad[]={"0", "-80", "65536", "99999999999999999999", "abc", "80x", "", "40", "60"};
  for (const char *total : bad) {
    Start(Entry("a.txt", (std::string("page=\"41\" pages=\"") + total + "\"").c_str(), MARKS));
    Session s;
    s.SetLetterSize(16);
    assert(s.Open(s.a) == 0);
    // Not trusted: the same page number, as without a total.
    Expect("a.txt", "41/120:11,61,");
  }
}
static void TestFixedLayoutNeverMoves() {
  Start(Entry("c.cbz", "page=\"5\" pages=\"20\"", "<bookmark page=\"9\"/>"));
  Session s;
  s.SetLetterSize(16);
  assert(s.Open(s.c) == 0);
  Expect("c.cbz", "5/-:9,");
}
static void TestFailedAndCancelledOpenings(const char *name) {
  const std::string start=Entry(name, "page=\"71\" pages=\"80\"", MARKS);
  Start(start);
  {
    Session s;
    Book &book=std::string(name) == "a.txt" ? s.a : s.e;
    s.SetLetterSize(10); // parse fails
    s.Open(book);
    s.Exit();
    Expect(name, "71/80:11,61,");
    if (book.format == FORMAT_EPUB) {
      s.SetLetterSize(8);
      s.app.selected=&book;
      s.app.mode=AppMode::Browser;
      assert(s.reader.OpenBook() == 0);
      s.reader.AdvanceCachePreparation({}); // half prepared
      assert(book.pages == 20);
      s.Exit(); // HOME and power off while preparing
      Expect(name, "71/80:11,61,");
      FrameInput cancel;
      cancel.keys_down=s.app.key.b;
      s.reader.AdvanceCachePreparation(cancel);
      s.Exit();
      Expect(name, "71/80:11,61,");
      // All pages built, then abandoned: the position was clamped to them.
      s.app.selected=&book;
      s.app.mode=AppMode::Browser;
      assert(s.reader.OpenBook() == 0);
      s.reader.preparation_->Step();
      s.reader.preparation_->Step();
      assert(book.position == 39);
      s.Exit();
      Expect(name, "71/80:11,61,");
      s.reader.AdvanceCachePreparation(cancel);
    }
    s.SetLetterSize(16);
    assert(s.Open(book) == 0);
    Expect(name, "106/120:16,91,");
  }
}
int main() {
  const char *dir=getenv("POSITION_TEST_DIR"); assert(dir);
  paths::prefs_path=std::string(dir) + "/prefs.xml";
  for (const char *name : {"a.txt", "b.txt", "e.epub"})
    page_counts[name]={{8, 40}, {10, 0}, {12, 80}, {16, 120}};
  page_counts["c.cbz"]={{12, 10}};
  for (const char *name : {"a.txt", "e.epub"}) {
    TestOtherBookOpenThenBigger(name);
    TestAcrossRestart(name);
    TestFailedAndCancelledOpenings(name);
    TestBackHistoryAcrossWrapFix(name);
    TestUnmarkedJump(name);
    TestSettingsRowsAfterRelayout(name);
    TestSettingsRowForgotten(name);
  }
  TestOpenBookRelayout();
  TestShrinkAndEnds();
  TestDamagedTotals();
  TestFixedLayoutNeverMoves();
  puts("PASS: position and bookmarks keep their place across layouts");
}
