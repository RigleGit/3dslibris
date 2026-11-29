#include "book/text_search.h"
#include "shared/text_token_constants.h"
#include <cassert>
#include <cstdio>
#include <vector>

struct Pages {
  std::vector<std::vector<uint32_t> > text;
  std::vector<page_search::Events> events;
  static bool Get(void *ctx, uint32_t i, text_search::PageView *view) {
    Pages &p = *(Pages *)ctx;
    if (i >= p.text.size()) return false;
    *view = {p.text[i].data(), p.text[i].size(), &p.events[i]};
    return true;
  }
  text_search::Source Source() { return {this, (uint32_t)text.size(), Get}; }
};
static text_search::Status Run(text_search::Engine &e, unsigned slice = 1) {
  unsigned calls = 0;
  while (e.GetStatus() == text_search::Searching && ++calls < 1000000) e.Pump(slice);
  assert(calls < 1000000);
  return e.GetStatus();
}
struct DeferredPages : Pages {
  bool ready = false;
  static text_search::PageAvailability Prepare(void *context, uint32_t page) {
    DeferredPages &p = *(DeferredPages *)context;
    return page == 1 && !p.ready ? text_search::PagePending
                                 : text_search::PageReady;
  }
};
int main() {
  {
    DeferredPages p;
    p.text = {{'a'}, {'b'}};
    p.events.resize(2);
    text_search::Engine engine;
    assert(engine.Configure("ab", false));
    text_search::Source source = {&p, 2, Pages::Get, DeferredPages::Prepare};
    engine.Start(source, {}, false, true);
    engine.Pump(1000);
    assert(engine.GetStatus() == text_search::Searching &&
           engine.IsWaitingForPage());
    const auto scanned = engine.Scanned();
    engine.Pump(1000);
    assert(engine.Scanned() == scanned);
    p.ready = true;
    assert(Run(engine) == text_search::Found);
    assert(engine.GetMatch().start == text_search::Position(0, 0));
    assert(engine.GetMatch().end == text_search::Position(1, 1));
  }

  {
    Pages large;
    large.text.assign(300,std::vector<uint32_t>(100,'x'));
    large.events.resize(300);
    text_search::Engine engine;
    assert(engine.Configure("missing",false));
    engine.Start(large.Source(),{},false,true);
    assert(Run(engine)==text_search::NotFound);
    // A forward traversal should not read the previous page again at every
    // boundary. Allow bounded normalization/lookahead overhead, not a second pass.
    assert(engine.Scanned()<=30100);
  }
  // Independent literal oracle for page boundaries, overlaps and both directions.
  for(unsigned trial=0,random=17;trial<100;++trial) {
    std::string text;
    Pages pages;
    for(unsigned page=0;page<5;++page) {
      std::vector<uint32_t> tokens;
      for(unsigned i=0;i<7;++i) {
        random=random*1664525u+1013904223u;
        char c="abc"[(random>>16)%3];text+=c;tokens.push_back(c);
      }
      pages.text.push_back(tokens);pages.events.push_back({});
    }
    const std::string query=trial%2 ? "ab" : "aa";
    const size_t anchor=(trial*11)%text.size();
    for(bool backward : {false,true}) for(bool include : {false,true}) {
      size_t expected=std::string::npos;
      for(size_t step=include?0:1;step<text.size();++step) {
        const size_t pos=backward ? (anchor+text.size()-step)%text.size() : (anchor+step)%text.size();
        if(text.compare(pos,query.size(),query)==0) {expected=pos;break;}
      }
      text_search::Engine engine;assert(engine.Configure(query,false));
      engine.Start(pages.Source(),{(uint32_t)(anchor/7),(uint32_t)(anchor%7)},backward,include);
      const auto status=Run(engine);
      if(expected==std::string::npos) assert(status==text_search::NotFound);
      else {
        assert(status==text_search::Found);
        assert(engine.GetMatch().start==text_search::Position(expected/7,expected%7));
      }
    }
  }
  // Optional hyphenation is invisible text, even across page/style boundaries.
  {
    Pages hyphen{{{'c','o','n',0xad,TEXT_BOLD_ON,'s'},
                  {'u','l','t',TEXT_BOLD_OFF,' ', 'x'}}, {{}, {}}};
    text_search::Engine engine;
    assert(engine.Configure("consult", true));
    engine.Start(hyphen.Source(), {}, false, true);
    assert(Run(engine) == text_search::Found);
    assert(engine.GetMatch().start == text_search::Position(0,0));
    assert(engine.GetMatch().end == text_search::Position(1,3));
    assert(engine.Configure("con\xC2\xADsult", true));
    engine.Start(hyphen.Source(), {}, false, true);
    assert(Run(engine) == text_search::Found);
    assert(engine.Configure("con-sult", false));
    engine.Start(hyphen.Source(), {}, false, true);
    assert(Run(engine) == text_search::NotFound);
  }
  // Trimming an entire excluded run must keep the following LTR text searchable.
  {
    Pages trimmed{{{'a','b','c',' ', 'o','k'}}, {{}}};
    page_search::Annotate(trimmed.events[0],3,page_search::RtlStart);
    page_search::Annotate(trimmed.events[0],5,page_search::RtlEnd);
    page_search::Annotate(trimmed.events[0],3,page_search::Space);
    assert(page_search::Valid(trimmed.events[0],6));
    text_search::Engine engine;
    assert(engine.Configure("ok",true));
    engine.Start(trimmed.Source(),{},false,true);
    assert(Run(engine)==text_search::Found && engine.GetMatch().start.token==4);
    page_search::Events adjacent;
    page_search::Annotate(adjacent,0,page_search::RtlStart);
    page_search::Annotate(adjacent,2,page_search::RtlEnd);
    page_search::Annotate(adjacent,2,page_search::RtlStart);
    page_search::Annotate(adjacent,4,page_search::RtlEnd);
    page_search::Annotate(adjacent,2,page_search::Space);
    assert(page_search::Valid(adjacent,2));
    assert(page_search::FlagsAt(adjacent,2)==(page_search::RtlEnd|page_search::Space));
  }
  Pages p{{{'c','a','f',0xe9,' ', 'a',0xf1,'o',' ', 'a','n','o',' ',
            'b','a','n','a','n','a',' ',TEXT_LINK_START,99,'t','e',TEXT_LINK_END},
           {'s','t',' ', 'c','a','f','e',0x301}}, {{}, {}}};
  text_search::Engine e;
  assert(e.Configure("CAFÉ", false));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::Found && e.GetMatch().start.token == 0);
  auto m = e.GetMatch();
  e.Start(p.Source(), m.start, false);
  assert(Run(e, 128) == text_search::Found && e.GetMatch().start.page == 1);
  e.Start(p.Source(), e.GetMatch().start, true);
  assert(Run(e) == text_search::Found && e.GetMatch().start.page == 0);
  assert(e.Configure("cafe", false));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::NotFound); // Do not match half an accented grapheme.
  assert(e.Configure("ano", true));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::Found && e.GetMatch().start.token == 9);
  assert(e.Configure("ana", false));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::Found && e.GetMatch().start.token == 14);
  e.Start(p.Source(), e.GetMatch().start, false);
  assert(Run(e) == text_search::Found && e.GetMatch().start.token == 16);
  e.Start(p.Source(), e.GetMatch().start, false);
  assert(Run(e) == text_search::Found && e.Wrapped() && e.GetMatch().start.token == 14);
  assert(e.Configure("ana", true));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::NotFound);
  assert(e.Configure("test", true));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::Found && e.GetMatch().start.token == 22 && e.GetMatch().end.page == 1);
  e.Start(p.Source(), {1, 0}, true);
  assert(Run(e) == text_search::Found && e.GetMatch().start.page == 0);
  assert(!e.Configure("  \t", false));
  assert(!e.Configure("שלום", false));
  assert(!e.Configure(std::string(129, 'a'), false));
  assert(e.Configure("no result", false));
  e.Start(p.Source(), {}, false, true);
  e.Pump(3); e.Cancel();
  assert(e.GetStatus() == text_search::Idle);
  p = {{{'a','b','\n','c','d',' ',TEXT_FONT_SIZE,123,'a','b',TEXT_IMAGE,7,'c','d'}}, {{}}};
  page_search::Annotate(p.events[0], 2, page_search::Skip);
  assert(e.Configure("abcd", false));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::Found && e.GetMatch().end.token == 5);
  e.Start(p.Source(), e.GetMatch().start, false);
  assert(Run(e) == text_search::NotFound);
  // Colour tokens carry an argument that must never be searched as text.
  p = {{{'a','b',TEXT_COLOR,TEXT_COLOR_FLAG|'c',TEXT_BG_COLOR,TEXT_COLOR_FLAG|'d','c','d',TEXT_BG_COLOR,0,'e'}}, {{}}};
  assert(e.Configure("abcde", false));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::Found);
  p = {{{'x', 0x5e9, 'a', 'b', 'c', ' ', 'o','k'}}, {{}}};
  page_search::Annotate(p.events[0], 2, page_search::RtlStart);
  page_search::Annotate(p.events[0], 5, page_search::RtlEnd);
  assert(e.Configure("abc", false));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::NotFound && e.ExcludedRtl());
  assert(e.Configure("ok", false));
  e.Start(p.Source(), {}, true, true);
  assert(Run(e) == text_search::Found && e.Wrapped());
  p = {{{'a',0x315,0x300}}, {{}}};
  assert(e.Configure("à̕", true));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::Found && e.GetMatch().end.token == 3);
  // Equivalent whitespace must not consume the cross-page lookahead budget.
  p = {{{'f','o','o'}, std::vector<uint32_t>(100, ' ')}, {{}, {}}};
  p.text[1].insert(p.text[1].end(), {'b','a','r'});
  assert(e.Configure("foo bar", true));
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::Found && e.GetMatch().end.page == 1);
  e.Start(p.Source(), {1, 103}, true);
  assert(Run(e) == text_search::Found && e.GetMatch().start.page == 0);
  p = {{{TEXT_LINK_START}}, {{}}};
  e.Start(p.Source(), {}, false, true);
  assert(Run(e) == text_search::Failed);
  p = {{std::vector<uint32_t>(20000, 'x')}, {{}}};
  assert(e.Configure("missing", false));
  e.Start(p.Source(), {}, false, true);
  const size_t memory = e.AuxiliaryBytes();
  e.Pump(10);
  assert(e.GetStatus() == text_search::Searching && e.Scanned() <= 10);
  assert(Run(e, 17) == text_search::NotFound && e.AuxiliaryBytes() == memory);
  std::puts("text search: Unicode, cross-page, overlap, wrap, whole words and cancellation passed");
}
