#include "reader/search_session.h"
#include "reader/reader_controls.h"
#include "app/app_mode.h"
#include "shared/menu_direction_utils.h"
#include "shared/orientation_utils.h"
#include <cassert>
#include <algorithm>
#include <cstdio>
#include <cstring>

Button::Button() {}
enum { KEY_L=1, KEY_R=2, KEY_DLEFT=4, KEY_DRIGHT=8, KEY_DUP=16,
       KEY_DDOWN=32, KEY_TOUCH=64 };
struct FrameInput { u32 keys_down=0, keys_held=0; uint64_t timestamp_ms=0; };
struct TouchCandidates {};
namespace touch {
void BuildCandidates(touchPosition,TouchCandidates*) {}
bool HitsButton(const TouchCandidates&,Button*,int) { return false; }
}
struct NavStack {
  unsigned pushes = 0;
  void Push(u16) { ++pushes; }
};
struct Book {
  NavStack back;
  NavStack &GetNavBackStack() { return back; }
  std::vector<std::vector<uint32_t>> pages{{'h','i','t'}, {'h','i','t'}, {'n','o'}, {'n','o'}, {'h','i','t'}};
  std::vector<page_search::Events> events{5};
  bool delayed_pages = false;
  std::vector<bool> ready;
  unsigned pending = 0, cache_advances = 0;
  bool HasPendingReflowPageRead() {
    return delayed_pages && !ready[pending];
  }
  int AdvanceReflowPageCache() {
    ++cache_advances;
    ready[pending] = true;
    return 0;
  }
  u16 position=0;
  unsigned GetOpenSessionId() { return 1; }
  unsigned GetLayoutRevision() { return 1; }
  unsigned GetPageCount() { return pages.size(); }
  int GetPosition() { return position; }
  void SetPosition(int p) { position=p; }
  unsigned char GetOrientation() { return 2; }
  bool IsCbz() { return false; }
  bool IsFixedLayout() { return false; }
  void ResetCbzFailureState() {}
  bool HasPendingReflowNavigation() { return false; }
  void ClearFocusedInlineLink() {}
  void ResetReadingPaceEstimate() {}
  void CancelReflowPageRequest() {}
};
namespace text_search {
Source FromBook(Book *b) {
  return {b, (uint32_t)b->pages.size(),
          [](void *ctx, uint32_t i, PageView *out) {
            Book &book = *(Book *)ctx;
            if (i >= book.pages.size())
              return false;
            *out = {book.pages[i].data(), book.pages[i].size(),
                    &book.events[i]};
            return true;
          },
          [](void *ctx, uint32_t i) {
            Book &book = *(Book *)ctx;
            if (!book.delayed_pages || book.ready[i])
              return PageReady;
            book.pending = i;
            return PagePending;
          }};
}
}
namespace book_renderer {
void ResetFixedLayoutViewportForNavigation(Book*) {}
}
namespace book_nav {
void DrawPage(Book*,Text*) {}
bool Jump(Book*,uint16_t,bool,bool=false);
void DrawArrival(Book*,Text*);
bool TurnPage(Book*,Text*,uint16_t*,uint16_t,int,bool);
}
struct App {
  Book book;
  u8 portrait_orientation=0;
  struct ScreenText : Text { void MarkAllScreensDirty() {} };
  std::unique_ptr<ScreenText> ts{new ScreenText};
  struct Keys {
    u32 a=128,b=256,x=512,y=4096,start=1024,select=2048;
    u32 l=KEY_L,r=KEY_R,dleft=KEY_DLEFT,dright=KEY_DRIGHT,dup=KEY_DUP,ddown=KEY_DDOWN;
    u32 left=0,right=0,up=0,down=0,zl=0,zr=0;
  } key;
  struct PrefsStub { uint8_t control_scheme_portrait=0, control_scheme_landscape=0; };
  std::unique_ptr<PrefsStub> prefs;
  AppMode mode=AppMode::Search;
  bool abort_work=false, abort_on_present=false;
  std::vector<std::string> search_logs;
  bool ShouldAbortWork() { return abort_work; }
  Book *GetCurrentBook() { return &book; }
  void ShowCurrentBookView() { mode=AppMode::Book; }
  void ShowLibraryView() { mode=AppMode::Browser; }
  void ShowSettingsView(bool) { mode=AppMode::Prefs; }
  void SetMode(AppMode m) { mode=m; }
  void PresentIfDirty() { if(abort_on_present) abort_work=true; }
  touchPosition MapTouch(const FrameInput&) { return {}; }
};
struct SwkbdState {};
enum { SWKBD_TYPE_NORMAL,SWKBD_NOTEMPTY_NOTBLANK,SWKBD_BUTTON_LEFT,
       SWKBD_BUTTON_RIGHT,SWKBD_BUTTON_NONE };
enum { SWKBD_PREDICTIVE_INPUT=1<<2,SWKBD_ALLOW_HOME=1<<5,SWKBD_ALLOW_POWER=1<<7 };
typedef int SwkbdButton;
static u32 keyboard_features=0;
static unsigned keyboard_inputs=0;
void swkbdInit(SwkbdState*,int,int,int) {}
void swkbdSetHintText(SwkbdState*,const char*) {}
void swkbdSetInitialText(SwkbdState*,const char*) {}
void swkbdSetValidation(SwkbdState*,int,int,int) {}
void swkbdSetButton(SwkbdState*,int,const char*,bool) {}
void swkbdSetFeatures(SwkbdState*,u32 flags) { keyboard_features=flags; }
int swkbdInputText(SwkbdState*,char*,size_t) { ++keyboard_inputs; return SWKBD_BUTTON_LEFT; }
int swkbdGetResult(SwkbdState*) { return 10; }
struct ReaderController {
  App &app_;
  std::unique_ptr<ReaderSearchSession> search_{new ReaderSearchSession};
  ReaderController(App &app):app_(app) {
    auto &s=*search_; s.book=&app.book;s.session=s.revision=1;s.pages=5;
    s.active=true;s.wait_release=false;s.editor=false;s.query="hit";
  }
  void ReportPageCacheError() {
    assert(false);
  }
  void DrawSearch() { search_->dirty=false; }
  void InvalidateSearch(bool) { search_->active=false; }
  void MarkProgressDirty(Book*) {}
  void TryPersistProgress(Book*,bool) {}
  void StartSearch(bool,bool);
  void RunSearchFrame(const FrameInput&);
  void EditSearchText();
};
void LogSearch(App &app,const ReaderSearchSession&,const char *reason) { app.search_logs.push_back(reason); }
#include "reader_search_under_test.inc"

void TestExistingSearchState() {
  App app;ReaderController reader(app);auto &s=*reader.search_;
  reader.StartSearch(false,true);
  while(s.engine.GetStatus()==text_search::Searching) reader.RunSearchFrame({});
  assert(s.has_match && app.book.position==0);
  FrameInput input;input.keys_down=KEY_DRIGHT;
  for(int i=0;i<3;++i) reader.RunSearchFrame(input);
  assert(app.book.position==3);
  input.keys_down=KEY_R;reader.RunSearchFrame(input);
  while(s.engine.GetStatus()==text_search::Searching) reader.RunSearchFrame({});
  assert(app.book.position==4 && !s.engine.Wrapped());
  assert(app.book.back.pushes==0); // a search result leaves X as it was
  // Inspecting the continuation of a cross-page match keeps its original anchor.
  app.book.pages={{'a','b'},{'c','d'},{'x'}};s.query="abcd";s.pages=3;
  app.book.position=0;reader.StartSearch(false,true);
  while(s.engine.GetStatus()==text_search::Searching) reader.RunSearchFrame({});
  assert(s.match.start.page==0 && s.match.end.page==1);
  reader.StartSearch(false,false); // cancel a still-pending traversal by paging
  input.keys_down=KEY_DRIGHT;reader.RunSearchFrame(input);
  assert(s.has_match && app.book.position==1);
  assert(s.message.find("Searching")==std::string::npos);
  input.keys_down=KEY_R;reader.RunSearchFrame(input);
  while(s.engine.GetStatus()==text_search::Searching) reader.RunSearchFrame({});
  assert(s.engine.GetStatus()==text_search::NotFound && app.book.position==1);
  // The platform ABI requires predictive input for kanji on Japanese systems.
  s.editor=true;reader.EditSearchText();
  assert((keyboard_features&SWKBD_PREDICTIVE_INPUT)!=0);
  assert((keyboard_features&(SWKBD_ALLOW_HOME|SWKBD_ALLOW_POWER))==(SWKBD_ALLOW_HOME|SWKBD_ALLOW_POWER));
  puts("PASS: search navigation anchors, continuation, cancellation message and keyboard features");
}

void FinishSearch(ReaderController &reader) {
  unsigned ticks=0;
  while(reader.search_->engine.GetStatus()==text_search::Searching && ++ticks<10000)
    reader.RunSearchFrame({});
  assert(ticks<10000);
}
void TestMappedShoulders() {
  for(bool swapped : {false,true}) {
    App app;ReaderController reader(app);
    app.key.l=swapped?KEY_R:KEY_L;app.key.r=swapped?KEY_L:KEY_R;
    app.book.position=1;reader.StartSearch(false,true);FinishSearch(reader);
    assert(app.book.position==1);
    FrameInput input;input.keys_down=app.key.r;
    reader.RunSearchFrame(input);FinishSearch(reader);
    assert(app.book.position==4);
    input.keys_down=app.key.l;reader.RunSearchFrame(input);FinishSearch(reader);
    assert(app.book.position==1);
  }
}
void TestStartFailure() {
  App app;ReaderController reader(app);auto &s=*reader.search_;
  app.book.position=app.book.GetPageCount();
  reader.StartSearch(false,true);
  assert(s.engine.GetStatus()==text_search::Failed);
  assert(s.editor && s.message=="No searchable pages");
}
void TestKeyboardDeferredByHome() {
  App app;ReaderController reader(app);auto &s=*reader.search_;
  s.editor=true;s.keyboard_pending=true;keyboard_inputs=0;
  app.abort_on_present=true;reader.RunSearchFrame({});
  assert(s.keyboard_pending && keyboard_inputs==0);
  app.abort_work=app.abort_on_present=false;
  reader.RunSearchFrame({});
  assert(!s.keyboard_pending && keyboard_inputs==1);
}
void TestExclusiveMatchEnd() {
  App app;ReaderController reader(app);auto &s=*reader.search_;
  app.book.pages={{'h','i','t',' ','h','i','t'},{'h','i','t'},{'h','i','t'}};
  app.book.position=1;s.pages=3;s.has_match=true;
  s.match.start={0,0};s.match.end={1,0};
  reader.StartSearch(false,false);FinishSearch(reader);
  assert(app.book.position==1 && s.match.start.page==1);
}
void TestContinuationMessage() {
  App app;ReaderController reader(app);auto &s=*reader.search_;
  app.book.pages={{'a','b'},{'c','d'},{'x'}};s.pages=3;s.query="abcd";
  reader.StartSearch(false,true);FinishSearch(reader);
  assert(s.message=="Match");
  FrameInput input;input.keys_down=KEY_DRIGHT;reader.RunSearchFrame(input);
  assert(app.book.position==1 && s.has_match && s.message=="Match");
}
void TestCancellationLogging() {
  for(u32 key : {512u,(u32)KEY_DRIGHT}) {
    App app;ReaderController reader(app);auto &s=*reader.search_;
    s.query="missing";reader.StartSearch(false,true);
    FrameInput input;input.keys_down=key;reader.RunSearchFrame(input);
    assert(app.search_logs==std::vector<std::string>{"cancel"});
  }
  App app;ReaderController reader(app);
  reader.StartSearch(false,true);reader.StartSearch(true,false);
  assert(app.search_logs==std::vector<std::string>{"cancel"});
}
void TestSearchConsumesMoreThanOnePendingPagePerFrame() {
  App app;
  ReaderController reader(app);
  auto &s = *reader.search_;
  app.book.pages.assign(80, {'a', 'b'});
  app.book.events.resize(80);
  app.book.delayed_pages = true;
  app.book.ready.assign(80, false);
  s.pages = 80;
  s.query = "missing";
  reader.StartSearch(false, true);
  reader.RunSearchFrame({});
  assert(s.engine.GetStatus() == text_search::NotFound);
  assert(app.book.cache_advances == 80);
}
// The console is held turned, so "down on screen" is physical left when turned
// left and physical right when turned right (D-pad and Circle Pad).
void TestEditorDirections() {
  for(u8 hand : {orientation_utils::ORIENT_TURNED_LEFT,orientation_utils::ORIENT_TURNED_RIGHT}) {
    App app;ReaderController reader(app);auto &s=*reader.search_;
    app.portrait_orientation=hand;
    app.key.up=1u<<13;app.key.down=1u<<14;app.key.left=1u<<15;app.key.right=1u<<16;
    const bool right=orientation_utils::IsTurnedRight(hand);
    const auto &k=app.key;
    const u32 next[]={right?k.dright:k.dleft,right?k.right:k.left,
                      right?k.dup:k.ddown,right?k.up:k.down};
    const u32 previous[]={right?k.dleft:k.dright,right?k.left:k.right,
                          right?k.ddown:k.dup,right?k.down:k.up};
    for(int i=0;i<8;++i) {
      s.editor=true;s.selected=1;
      FrameInput input;input.keys_down=i<4?next[i]:previous[i-4];
      reader.RunSearchFrame(input);
      assert(s.selected==(i<4?2:0));
    }
  }
}

int main(int argc,char **argv) {
  struct Case {
    const char *name;
    void (*run)();
  } cases[] = {
      {"editor-directions", TestEditorDirections},
      {"pending-pages", TestSearchConsumesMoreThanOnePendingPagePerFrame},
      {"existing", TestExistingSearchState},
      {"shoulders", TestMappedShoulders},
      {"start-failure", TestStartFailure},
      {"keyboard-home", TestKeyboardDeferredByHome},
      {"exclusive-end", TestExclusiveMatchEnd},
      {"continuation", TestContinuationMessage},
      {"cancel-log", TestCancellationLogging}};
  bool ran=false;
  for(const auto &c:cases) if(argc==1 || (argc==2 && strcmp(argv[1],c.name)==0)) {
    c.run();ran=true;
  }
  assert(ran);
  puts("PASS: reader search state contracts");
}
