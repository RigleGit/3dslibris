#include "formats/epub/epub_relayout_memo_utils.h"
#include "reader/book_switch_utils.h"
#include "formats/common/book_error.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
typedef unsigned char u8;

// Collaborators only store state and observe Close. The real transition must
// detach the current book before invoking external cleanup.
struct App;
struct Book {
  App *owner=nullptr; bool require_detached=false; int closes=0;
  unsigned open_session=0;
  void SetOpenSessionId(unsigned value) { open_session=value; }
  void Close();
  int pages=0, position=0;
  int GetPageCount() const { return pages; }
  int GetPosition() const { return position; }
  // As Book::SetPosition: out of range goes to the nearest page.
  void SetPosition(int pos) { position = pos >= pages ? pages - 1 : pos; }
  bool IsCbz() const { return false; }
  void ResetCbzFailureState() {}
  void ResetCbzTransientViewState() {}
};
enum class AppMode { Browser, Book };
struct Text {};
namespace orientation_utils { bool IsTurnedRight(int) { return false; } }
namespace book_nav { void DrawPage(Book *, Text *) {} }
struct App {
  Book *current=nullptr; Book *selected=nullptr; unsigned int session=7;
  std::string status;
  struct { int orientation=0; } reader_layout;
  struct { Text *get() { return nullptr; } } ts;
  AppMode GetMode() const { return AppMode::Book; }
  void ShowCurrentBookView() {}
  Book *GetCurrentBook() const { return current; }
  Book *GetSelectedBook() const { return selected; }
  void PrintStatus(const char *value) { status=value; }
  void SetCurrentBook(Book *value) { current=value; }
  void SetCurrentBookSessionId(unsigned int value) { session=value; }
};
void Book::Close() {
  if (require_detached) {
    assert(owner && owner->current == nullptr);
    assert(owner->session == 0);
  }
  ++closes;
}
#define DBG_LOGF(...) ((void)0)
#define DBG_LOG(...) ((void)0)
static int parse_result=0;
namespace book_parser {
int Open(Book *book) {
  assert(book && book->open_session == 42);
  assert(book->owner && !book->owner->current && !book->owner->session);
  return parse_result;
}
}
namespace reader_internal {
void ResetBookRenderState(App *, bool, const char *) {}
#include "book_switch_under_test.inc"
}
static void TestSynchronousOpenFailure() {
  using namespace reader_internal;
  App app;
  Book current, selected;
  current.owner=&app; current.require_detached=true;
  selected.owner=&app;
  app.current=&current; app.selected=&selected;
  parse_result=12;
  assert(OpenSelectedBook(&app, 42) == 12);
  assert(current.closes == 1 && !app.current && app.session == 0);
  assert(selected.open_session == 42 && app.status == "error (12)");
  app.selected=nullptr;
  assert(OpenSelectedBook(&app, 42) == 254);
}
static void TestReusedBookKeepsPositionInRange() {
  App app; Book book; app.selected=&book; book.pages=80;
  const int saved[]={47, 79, 80, 200}, expected[]={47, 79, 79, 79};
  for (int i=0; i<4; ++i) {
    book.position=saved[i];
    assert(reader_internal::ReuseParsedBook(&app));
    if (book.position != expected[i]) {
      fprintf(stderr, "reuse from %d: expected %d, got %d\n", saved[i], expected[i], book.position);
      std::exit(1);
    }
  }
}
static void TestSwitchAndFailedOpenCleanup() {
  using namespace reader_internal;
  App app; Book current, next; current.owner=&app; current.require_detached=true;
  DetachCurrentBookForSwitch(nullptr, &next, 8, "test");
  DetachCurrentBookForSwitch(&app, &next, 8, "test");
  assert(current.closes == 0 && next.closes == 0);
  app.current=&current;
  DetachCurrentBookForSwitch(&app, &current, 8, "test");
  assert(current.closes == 0 && app.current == &current && app.session == 7);
  DetachCurrentBookForSwitch(&app, &next, 8, "test");
  assert(current.closes == 1 && next.closes == 0 && app.current == nullptr);
  app.current=&current; app.session=9;
  DetachCurrentBookForSwitch(&app, nullptr, 0, "leave");
  assert(current.closes == 2 && app.current == nullptr);
  CloseFailedOpenBook(&app, nullptr, 8, "missing");
  CloseFailedOpenBook(&app, &next, 8, "aborted");
  assert(next.closes == 1 && current.closes == 2);
}

namespace {

[[noreturn]] void Fail(const std::string &msg) {
  fprintf(stderr, "%s\n", msg.c_str());
  std::exit(1);
}

void ExpectTrue(const char *label, bool value) {
  if (!value)
    Fail(std::string(label) + ": expected true");
}

void ExpectFalse(const char *label, bool value) {
  if (value)
    Fail(std::string(label) + ": expected false");
}

void ExpectCString(const char *label, const char *actual, const char *expected) {
  if (std::string(actual ? actual : "") != std::string(expected)) {
    Fail(std::string(label) + ": expected " + expected + ", got " +
         (actual ? actual : "(null)"));
  }
}


} // namespace

int main() {
  TestSwitchAndFailedOpenCleanup();
  TestSynchronousOpenFailure();
  TestReusedBookKeepsPositionInRange();
  return 0;
}
