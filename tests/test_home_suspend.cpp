#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
#include "reader/image_viewer_session.h"
// Rendering is not part of this CPU-only lifecycle test.
Button::Button() {}
#define DBG_LOGF(...) ((void)0)
enum APT_HookType { APTHOOK_ONSUSPEND, APTHOOK_ONRESTORE, APTHOOK_ONSLEEP,
                    APTHOOK_ONWAKEUP, APTHOOK_ONEXIT };
struct State {
  bool suspended=false, resume=false, handled=false, exit=false;
  void SetSuspended(bool v) { suspended=v; }
  void SetResumePending(bool v) { resume=v; }
  void SetSuspendHandled(bool v) { handled=v; }
  void SetExitRequested(bool v) { exit=v; }
  bool IsSuspended() const { return suspended; }
};
static std::vector<std::string> events;
static int stats_ended = 0;
struct Book;
struct ReaderController;
struct App {
  State lifecycle_state_;
  Book *current=nullptr;
  ReaderController *reader=nullptr;
  bool touch=true;
  int last_x=10, last_y=20, deferred=30;
  Book *GetCurrentBook() { return current; }
  void SetPdfTouchDragActive(bool v) { touch=v; }
  void SetPdfTouchLastX(int v) { last_x=v; }
  void SetPdfTouchLastY(int v) { last_y=v; }
  void SetPdfDeferredReadyAtMs(int v) { deferred=v; }
  void EndReadingSession() { ++stats_ended; }
  void OnReaderAppletSuspendRequested();
  void HandleAppletHook(APT_HookType);
};
struct Book {
  struct MuPdfState { void *worker=(void*)1; } pdf;
  struct CbzState {} cbz;
  MuPdfState *mupdf_state=&pdf;
  CbzState *cbz_state=&cbz;
  enum Format { Reflowable, Pdf, Cbz } format=Pdf;
  bool IsPdf() { return format == Pdf; }
  bool IsCbz() { return format == Cbz; }
  bool IsFixedLayout() const { return format != Reflowable; }
  void FinishShutdownReflowWorker() { events.push_back("reflow-finish"); }
  void SuspendFixedLayoutWorkers();
  void ResumeFixedLayoutWorkers();
  void ResetCbzTransientViewState(bool restart) {
    assert(restart); events.push_back("cbz-restart");
  }
  void ReleaseMuPdfMemoryForSuspend() {
    assert(!pdf.worker && "resources must survive until worker join");
    events.push_back("pdf-release");
  }
};
void SignalMuPdfWorkerShutdown(Book::MuPdfState *) { events.push_back("pdf-signal"); }
void SignalCbzWorkerShutdown(Book::CbzState *) { events.push_back("cbz-signal"); }
void ShutdownMuPdfWorker(Book::MuPdfState *s) {
  events.push_back("pdf-join"); s->worker=nullptr;
}
void InitMuPdfWorker(Book::MuPdfState *s) {
  assert(events.back() == "pdf-release");
  events.push_back("pdf-init"); s->worker=(void*)1;
}
struct PreparationSignals {
  bool paused=false;
  void SignalPause(){paused=true;}
  void SignalResume(){paused=false;}
};
namespace reflow_input { void OnAppletResumed() {} }
namespace book_renderer {
unsigned GetFixedLayoutDeferredDelayMs(Book *book) { return book->IsPdf() ? 25 : 0; }
}
struct ReaderController {
  struct Search { bool dirty=false; } search;
  Search *search_=&search;
  void OnAppletResumed();
  std::unique_ptr<PreparationSignals> preparation_;
  App &app_;
  std::unique_ptr<ReaderImageViewerSession> image_viewer_;
  explicit ReaderController(App &app) : app_(app) {}
  void OnAppletSuspendRequested();
  void SuspendImageViewer();
};
void App::OnReaderAppletSuspendRequested() {
  assert(lifecycle_state_.suspended && !lifecycle_state_.resume);
  reader->OnAppletSuspendRequested();
}
namespace screen_idle {
struct Controller { void Restore() {} void ResetTimer(uint64_t) {} };
Controller *Instance() { return nullptr; }
}
#include "home_suspend_under_test.inc"
int main() {
  App app; Book b; app.current=&b;
  ReaderController reader(app); app.reader=&reader;
  reader.preparation_.reset(new PreparationSignals);
  app.lifecycle_state_.resume=true;
  // The complete synchronous hook path must prepare the current book before
  // aptMainLoop yields; only the main-loop resume path may join or free.
  app.HandleAppletHook(APTHOOK_ONSUSPEND);
  assert(reader.preparation_->paused);
  assert((events == std::vector<std::string>{"pdf-signal"}));
  assert(app.lifecycle_state_.suspended && app.lifecycle_state_.handled);
  assert(stats_ended == 1);  // reading clock stops before HOME/sleep
  assert(!app.touch && app.last_x == -1 && app.last_y == -1 && app.deferred == 0);
  app.HandleAppletHook(APTHOOK_ONRESTORE);
  assert(!app.lifecycle_state_.suspended && app.lifecycle_state_.resume);
  assert(reader.preparation_->paused && !reader.search.dirty);
  reader.OnAppletResumed();
  assert(!reader.preparation_->paused && reader.search.dirty && app.deferred == 25);
  assert((events == std::vector<std::string>{"pdf-signal", "reflow-finish", "pdf-join", "pdf-release", "pdf-init"}));

  events.clear(); b.format=Book::Cbz;
  app.HandleAppletHook(APTHOOK_ONSLEEP);
  assert((events == std::vector<std::string>{"cbz-signal"}));
  app.HandleAppletHook(APTHOOK_ONWAKEUP);
  assert(!app.lifecycle_state_.suspended && app.lifecycle_state_.resume);
  reader.OnAppletResumed();
  assert(!reader.preparation_->paused && app.deferred == 0);
  assert((events == std::vector<std::string>{"cbz-signal", "reflow-finish", "cbz-restart"}));
  events.clear();
  b.format=Book::Reflowable;
  reader.image_viewer_.reset(new ReaderImageViewerSession);
  ReaderImageViewerSession &viewer = *reader.image_viewer_;
  viewer.book = &b; viewer.page = 7; viewer.selection = 3;
  viewer.session = 42; viewer.revision = 8;
  viewer.loading = viewer.dirty = viewer.wait_release = false;
  viewer.preview_ready = true;
  viewer.viewport.zoom_index = 5;
  viewer.viewport.center_x = 0.75f;
  viewer.viewport.interaction_active = true;
  assert(viewer.image.Allocate(1024, 1024));
  assert(viewer.preview.Allocate(64, 64));
  app.HandleAppletHook(APTHOOK_ONSUSPEND);
  assert(events.empty());
  assert(!viewer.image.pixels && !viewer.preview.pixels);
  assert(viewer.suspended && viewer.loading && viewer.dirty && viewer.wait_release);
  assert(!viewer.preview_ready && !viewer.viewport.interaction_active);
  assert(viewer.book == &b && viewer.page == 7 && viewer.selection == 3);
  assert(viewer.session == 42 && viewer.revision == 8);
  assert(viewer.viewport.zoom_index == 5 && viewer.viewport.center_x == 0.75f);
  // Repeated HOME/sleep notifications must remain safe and keep the session.
  app.HandleAppletHook(APTHOOK_ONSLEEP);
  assert(!viewer.image.pixels && !viewer.preview.pixels && events.empty());
  b.format=Book::Pdf; b.pdf.worker=nullptr;
  app.HandleAppletHook(APTHOOK_ONSUSPEND);
  assert(events.empty());
  b.ResumeFixedLayoutWorkers();
  assert((events == std::vector<std::string>{"pdf-release", "pdf-init"}));
  events.clear(); b.mupdf_state=nullptr; b.cbz_state=nullptr;
  b.SuspendFixedLayoutWorkers(); b.ResumeFixedLayoutWorkers();
  app.current=nullptr;
  app.HandleAppletHook(APTHOOK_ONSUSPEND);
  assert(events.empty());
  // An opening session can be paused before any book becomes current.
  assert(reader.preparation_->paused);
  app.HandleAppletHook(APTHOOK_ONRESTORE);
  reader.OnAppletResumed();
  assert(!reader.preparation_->paused && events.empty());
  app.HandleAppletHook(APTHOOK_ONEXIT);
  assert(app.lifecycle_state_.exit && events.empty());
  puts("PASS: HOME releases isolated image buffers and preserves session; fixed-layout resume joins before releasing");
}
