#pragma once
#include <set>
#include <utility>

#include "formats/common/xml_book_parser.h"
#include "book/book_search_source.h"
#include "formats/epub/epub_stylesheet_utils.h"
#include "shared/orientation_utils.h"

#include <unistd.h>

namespace {

// Page consumes geometry supplied by the image renderer; it must not guess
// a full-width band or merge a linked image into neighboring text targets.
void TestImageSelectionGeometry() {
  TestCtx tc;
  tc.text.capture_rendered_text = true;
  Text &text = tc.text;
  u16 left = 0, right = 0;
  text.screentop = &left; text.screenbottom = &right;
  Book book(tc.ctx);
  Page &page = *book.AppendPage();
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_INLINE;
  plan.draw_width = 40; plan.draw_height = 20;
  ConfigureBookInlineImageStub({40,20,true}, plan, true);
  ConfigureBookInlineImageDrawBounds({31,17,71,37});
  u32 image[INLINE_IMAGE_TOKEN_WORDS];
  EncodeInlineImageTokens(plan, 0, 5, image);
  std::vector<u32> tokens = {TEXT_LINK_START, 1, 'a'};
  tokens.insert(tokens.end(), image, image + INLINE_IMAGE_TOKEN_WORDS);
  tokens.insert(tokens.end(), {'b', TEXT_LINK_END, TEXT_SCREEN_BREAK});
  tokens.insert(tokens.end(), image, image + INLINE_IMAGE_TOKEN_WORDS);
  page.SetBuffer(tokens.data(), (int)tokens.size());
  page.Draw(&text);
  const auto &items = page.GetRenderedSelectables();
  ExpectIntEq("linked image keeps both text fragments", items.size(), 4);
  ExpectTrue("image is a single target with two actions",
      items[1].kind == Page::IMAGE && items[1].href_id == 1 && items[1].image_id == 5);
  ExpectTrue("selection consumes actual image bounds",
      items[1].bounds.x0 == 31 && items[1].bounds.y0 == 17 &&
      items[1].bounds.x1 == 71 && items[1].bounds.y1 == 37);
  ExpectTrue("repeated images retain occurrence and screen",
      items[1].token_offset == 7 && items[3].token_offset == 16 &&
      items[1].screen_index == 0 && items[3].screen_index == 1);
  const u32 plain[] = {'x'};
  page.SetBuffer(plain, 1); page.Draw(&text);
  ExpectTrue("redraw replaces stale image targets", page.GetRenderedSelectables().empty());
  ResetBookInlineImageStubState();
}

// Omitting an image must also omit its CSS/layout side effects, while the
// surrounding link and caption remain usable. Literal glyph spacing is the oracle.
void TestDisabledImageLayout() {
  const char *documents[]={
      "<html><body><p><a href='#end'>A<img src='tiny.png' "
      "style='display:block;font-size:300%;margin-top:10em;page-break-after:always'/>B</a></p>"
      "<figure><image href='tiny.png'/><figcaption>Caption</figcaption></figure>"
      "<p id='end'>C</p></body></html>",
      "<html><body><img src='tiny.png' width='300' height='400'/></body></html>"};
  for(int i=0;i<2;++i) {
    bool disabled=true;
    TestCtx tc;tc.ctx.disable_ebook_images=&disabled;
    tc.paragraph_spacing=0;tc.text.SetPixelSize(14);
    tc.text.capture_rendered_text=true;
    u16 left=0,right=0;
    tc.text.screentop=&left;tc.text.screenbottom=&right;
    Book book(tc.ctx);
    parsedata_t p=MakeParseData(tc,book);
    p.docpath="book.xhtml";
    ExpectTrue("disabled image document parses",
        xml_parse_utils::ParseXmlString(documents[i],MakeXmlOpts(&p)).ok);
    ExpectIntEq("disabled image creates no extra image pages",book.GetPageCount(),1);
    ExpectFalse("disabled image leaves no drawing token",
        BufContains(book.GetPage()->GetBuffer(),book.GetPage()->GetLength(),TEXT_IMAGE));
    book.GetPage()->Draw(&tc.text);
    if(i==0) {
      ExpectTrue("image omission preserves authored letters and caption",
          tc.text.rendered_ascii=="ABCaptionC");
      const auto &glyphs=tc.text.rendered_glyphs;
      ExpectTrue("omitted styled image reserves no horizontal or vertical space",
          glyphs.size()>=2 && glyphs[0].codepoint=='A' && glyphs[1].codepoint=='B' &&
          glyphs[1].x-glyphs[0].x==8 && glyphs[1].y==glyphs[0].y);
      const auto &items=book.GetPage()->GetRenderedSelectables();
      ExpectTrue("text link remains usable after image omission",
          !items.empty() && items[0].kind==Page::TEXT_LINK);
      for(const auto &item:items)
        ExpectTrue("disabled images have no selection target",item.kind!=Page::IMAGE);
    } else {
      ExpectTrue("image-only document remains a safe empty page",
          tc.text.rendered_ascii.empty() && book.GetPage()->GetRenderedSelectables().empty());
    }
  }
}

void TestSearchHighlightGeometry() {
  TestCtx tc;
  Text &text = tc.text;
  text.capture_rendered_text = true;
  text.display.width = 240;
  u16 left = 0, right = 0;
  text.screentop = &left; text.screenbottom = &right;
  Book book(tc.ctx);
  Page &page = *book.AppendPage();
  const u32 content[] = {'x','a','b','\n','c','d','y'};
  page.SetBuffer(content, 7);
  Page::Highlight highlight = {1, 6};
  page.Draw(&text, &highlight);
  ExpectTrue("highlight leaves all glyphs visible", text.rendered_ascii == "xabcdy");
  ExpectTrue("one highlight rectangle per matching line", text.rendered_rects.size() == 2);
  const Text::RenderedRect &first = text.rendered_rects[0];
  const Text::RenderedRect &second = text.rendered_rects[1];
  ExpectTrue("first highlight excludes preceding x", first.x0 == 19 && first.x1 == 37);
  ExpectTrue("second highlight excludes following y", second.x0 == 11 && second.x1 == 29);
  ExpectTrue("highlight follows line break", first.y1 < second.y1);
  text.rendered_rects.clear();
  page.Draw(&text);
  ExpectTrue("ordinary reading has no search decoration", text.rendered_rects.empty());
  const u32 edge_content[]={'a'};
  page.SetBuffer(edge_content,1);highlight={0,1};
  text.display.width=20;text.margin.right=0;
  page.Draw(&text,&highlight);
  ExpectTrue("highlight reaches the final screen column",
      text.rendered_rects.size()==1 && text.rendered_rects[0].x1==20);
  text.rendered_rects.clear();text.display.width=240;
  text.margin.top=text.LogicalHeightFor(true)-text.GetHeight()-3;
  text.margin.bottom=0;
  page.Draw(&text,&highlight);
  ExpectTrue("highlight reaches the final screen row",
      text.rendered_rects.size()==1 && text.rendered_rects[0].y1==text.LogicalHeightFor(true));
}


// The oracle is the authored prose, independent of page/token extraction.
void TestSearchSurvivesPagination() {
  for (int px : {12, 24}) {
    for (int width : {120, 240}) {
      TestCtx tc;
      tc.text.SetPixelSize(px);
      tc.text.display.width = width;
      Book book(tc.ctx);
      parsedata_t p = MakeParseData(tc, book);
      p.base_font_size_px = px;
      p.pen.y = tc.text.margin.top + tc.text.GetHeight();
      p.coalesce_text_segments = true;
      std::string html = "<html><body>";
      for (int i = 0; i < 25; ++i)
        html += "<p>" + std::string(220, 'x') + "needle<b>work</b> café año.</p>";
      html += "<pre>preformatted wrapping needlework</pre></body></html>";
      ExpectTrue("search layout fixture parses",
                 xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
      ExpectTrue("search fixture crosses pages", book.GetPageCount() > 1);
      text_search::Engine engine;
      ExpectTrue("configure cross-style phrase", engine.Configure("needlework CAFÉ año", false));
      engine.Start(text_search::FromBook(&book), {}, false, true);
      int found = 0;
      unsigned ticks = 0;
      while (++ticks < 1000000) {
        if (engine.Pump(13) == text_search::Searching) continue;
        if (engine.GetStatus() != text_search::Found || engine.Wrapped()) break;
        ++found;
        engine.Start(text_search::FromBook(&book), engine.GetMatch().start, false);
      }
      ExpectTrue("incremental search terminates", ticks < 1000000);
      ExpectIntEq("same 25 authored phrases survive reflow", found, 25);
      ExpectTrue("configure preformatted phrase", engine.Configure("preformatted wrapping needlework", true));
      engine.Start(text_search::FromBook(&book), {}, false, true);
      ticks = 0;
      while (engine.Pump(17) == text_search::Searching && ++ticks < 1000000) {}
      ExpectTrue("preformatted visual wrapping preserves phrase", engine.GetStatus() == text_search::Found);
    }
  }
}

// A buffer-only continuity assertion misses text abandoned by Page::Draw
// when the paginator has placed more lines on a screen than it can display.
void TestXmlPageRenderingContinuity() {
  for (unsigned char orientation = 0; orientation < 3; orientation++) {
    for (int pixel_size : {12, 14, 20, 24}) {
      for (int line_spacing : {0, 2, 6}) {
        for (bool coalesced : {false, true}) {
          TestCtx tc;
          tc.ctx.orientation = &orientation;
          tc.paragraph_spacing = 0;
          tc.text.SetPixelSize((u8)pixel_size);
          tc.text.linespacing = line_spacing;
          tc.text.display.width = 240;
          tc.text.landscape = orientation_utils::IsLandscape(orientation);
          tc.text.capture_rendered_text = true;
          u16 left = 0, right = 0;
          tc.text.screentop = &left;
          tc.text.screenbottom = &right;
          Book book(tc.ctx);

          std::string expected;
          std::string html = "<html><body>";
          for (int paragraph = 0; paragraph < 10; paragraph++) {
            html += "<p>";
            for (int word = 0; word < 150; word++) {
              char token[32];
              snprintf(token, sizeof(token), "w%02d%03d", paragraph, word);
              expected += token;
              html += token;
              html += ' ';
            }
            html += "</p>";
          }
          html += "</body></html>";

          if (coalesced) {
            // EPUB combines text callbacks. Start with a valid baseline here
            // to isolate the screen-metrics regression from initialization.
            parsedata_t p = MakeParseData(tc, book);
            p.base_font_size_px = (u8)pixel_size;
            p.pen.y = tc.text.margin.top + tc.text.GetHeight();
            p.coalesce_text_segments = true;
            const xml_parse_utils::XmlParseResult result =
                xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p));
            ExpectTrue("coalesced XML parses", result.ok);
          } else {
            // Exercise production initialization and streamed XML callbacks,
            // the same entry point used by FB2.
            char filename[] = "/tmp/3dslibris-render-XXXXXX";
            const int fd = mkstemp(filename);
            ExpectTrue("render fixture created", fd >= 0);
            FILE *file = fdopen(fd, "wb");
            ExpectTrue("render fixture opened", file != nullptr);
            const size_t written = fwrite(html.data(), 1, html.size(), file);
            fclose(file);
            ExpectTrue("render fixture written", written == html.size());
            const u8 result = xml_book_parser::ParseXmlBookFile(
                &book, filename, true, BuildBookParseDeps(&book), nullptr,
                nullptr);
            unlink(filename);
            ExpectIntEq("streamed XML parses", result, 0);
          }

          ExpectTrue("render fixture spans pages", book.GetPageCount() > 1);
          for (int page = 0; page < book.GetPageCount(); page++)
            book.GetPage(page)->Draw(&tc.text);
          if (tc.text.rendered_ascii != expected) {
            fprintf(stderr,
                    "render continuity: orientation=%u px=%d spacing=%d "
                    "coalesced=%d expected=%zu drawn=%zu clipped=%d\n",
                    orientation, pixel_size, line_spacing, coalesced,
                    expected.size(), tc.text.rendered_ascii.size(),
                    tc.text.clipped_glyphs);
          }
          ExpectTrue("every word is drawn once and in order",
                     tc.text.rendered_ascii == expected);
          ExpectIntEq("no glyph falls outside the reading area",
                      tc.text.clipped_glyphs, 0);
        }
      }
    }
  }
}

// Rows the renderer can place on each screen, measured by drawing a long
// run of single-glyph rows (independent of the paginator's own arithmetic).
void MeasureRendererScreenRows(unsigned char orientation, int pixel_size,
                               int spacing, int *rows0, int *rows1) {
  TestCtx tc;
  tc.text.SetPixelSize((u8)pixel_size);
  tc.text.linespacing = spacing;
  tc.ctx.orientation = &orientation;
  tc.paragraph_spacing = 0;
  tc.text.display.width = 240;
  tc.text.landscape = orientation_utils::IsLandscape(orientation);
  tc.text.capture_rendered_text = true;
  u16 left = 0, right = 0;
  tc.text.screentop = &left;
  tc.text.screenbottom = &right;
  Book book(tc.ctx);
  Page &page = *book.AppendPage();
  std::vector<u32> buf;
  for (int row = 0; row < 200; row++) {
    buf.push_back('a');
    buf.push_back('\n');
  }
  page.SetBuffer(buf.data(), (u32)buf.size());
  page.Draw(&tc.text);
  *rows0 = 0;
  *rows1 = 0;
  for (const Text::RenderedGlyph &g : tc.text.rendered_glyphs) {
    if (g.screen == (orientation_utils::FirstScreenIsLeft(orientation) ? &left : &right))
      (*rows0)++;
    else
      (*rows1)++;
  }
}

// Geometry shared by the #198 tests: nothing is drawn past the right margin or
// the physical bottom of its screen, and nothing on the first screen is drawn
// below the renderer's own clip (that strip belongs to the status HUD on the
// portrait left screen). Returns the number of violations.
int CountGeometryViolations(const Text &text, unsigned char orientation,
                            int *clipped) {
  int bad = 0;
  *clipped = text.clipped_glyphs;
  const bool first_left = orientation_utils::FirstScreenIsLeft(orientation);
  const int compact =
      text_render_layout_utils::ResolveCompactReadingBottomMargin(text.margin.bottom);
  const int first_margin =
      text_render_layout_utils::ResolveReadingScreenRenderBottomMarginForOrientation(
          orientation, 0, text.margin.bottom, compact);
  for (const Text::RenderedGlyph &g : text.rendered_glyphs) {
    if (g.codepoint <= 32)
      continue;
    const bool left = g.screen == text.screentop;
    if (g.x + g.width > text.LogicalWidthFor(left) - text.margin.right)
      bad++;
    if (g.y > text.LogicalHeightFor(left))
      bad++;
    if (left == first_left && g.y > text.LogicalHeightFor(left) - first_margin)
      bad++;
  }
  return bad;
}

// Issue #198: a first screen holding one row more than expected. The renderer
// follows the paginator's SCREEN_BREAK, so every row lands on its own renderer
// row; a row that would reach the HUD strip is clipped (see the second case).
struct ScreenBreakCaseResult {
  bool chars_ok;
  int row_conflicts;
  int geometry;
  int clipped;
  size_t drawn, expected;
};

ScreenBreakCaseResult RunScreenBreakCase(unsigned char orientation,
                                         int pixel_size, int spacing,
                                         int rows0, int rows1) {
  TestCtx tc;
  tc.ctx.orientation = &orientation;
  tc.paragraph_spacing = 0;
  tc.text.SetPixelSize((u8)pixel_size);
  tc.text.linespacing = spacing;
  tc.text.display.width = 240;
  tc.text.landscape = orientation_utils::IsLandscape(orientation);
  tc.text.capture_rendered_text = true;
  u16 left = 0, right = 0;
  tc.text.screentop = &left;
  tc.text.screenbottom = &right;
  Book book(tc.ctx);
  Page &page = *book.AppendPage();

  std::vector<u32> buf;
  std::string expected;
  std::vector<size_t> row_end;  // cumulative glyph count per paginator row
  auto add_row = [&](char tag, int n, bool newline_after) {
    char word[16];
    snprintf(word, sizeof(word), "%c%03d", tag, n);
    for (const char *c = word; *c; ++c)
      buf.push_back((u32)(unsigned char)*c);
    expected += word;
    row_end.push_back(expected.size());
    if (newline_after)
      buf.push_back('\n');
  };
  // The paginator's screen 0 holds one row more than the renderer's limit.
  for (int n = 0; n <= rows0; n++) {
    if (n == rows0) {
      // An argument word equal to '\n' must not be read as a line break when
      // the renderer looks ahead for the screen break.
      buf.push_back(TEXT_IMAGE_PLAN);
      buf.insert(buf.end(), 3, '\n');
    }
    add_row('A', n, n < rows0);
  }
  buf.push_back(TEXT_SCREEN_BREAK);
  for (int n = 0; n < rows1; n++)
    add_row('B', n, n + 1 < rows1);
  page.SetBuffer(buf.data(), (u32)buf.size());
  page.Draw(&tc.text);

  ScreenBreakCaseResult r;
  r.chars_ok = tc.text.rendered_ascii == expected;
  r.drawn = tc.text.rendered_ascii.size();
  r.expected = expected.size();
  // Row geometry: one (screen,y) per paginator row, never shared.
  r.row_conflicts = 0;
  std::vector<const Text::RenderedGlyph *> glyphs;
  for (const Text::RenderedGlyph &g : tc.text.rendered_glyphs)
    if (g.codepoint > 32)
      glyphs.push_back(&g);
  if (glyphs.size() != expected.size())
    r.row_conflicts++;
  std::set<std::pair<u16 *, int>> used;
  size_t row = 0, start = 0;
  for (size_t k = 0; k < glyphs.size() && row < row_end.size(); k++) {
    if (k >= row_end[row]) {
      row++;
      start = k;
    }
    if (row >= row_end.size())
      break;
    if (k == start) {
      if (!used.insert({glyphs[k]->screen, glyphs[k]->y}).second)
        r.row_conflicts++;  // two paginator rows share one renderer row
    } else if (glyphs[k]->screen != glyphs[start]->screen ||
               glyphs[k]->y != glyphs[start]->y) {
      r.row_conflicts++;    // one paginator row split over two rows
    }
  }
  r.geometry = CountGeometryViolations(tc.text, orientation, &r.clipped);
  return r;
}

void TestScreenBreakDisagreementNeverDropsText() {
  bool all_ok = true;
  for (unsigned char orientation = 0; orientation < 3; orientation++) {
    const bool first_left = orientation_utils::FirstScreenIsLeft(orientation);
    const bool landscape = orientation_utils::IsLandscape(orientation);
    Text probe;
    const int physical = landscape ? 240 : (first_left ? 400 : 320);
    const int compact =
        text_render_layout_utils::ResolveCompactReadingBottomMargin(probe.margin.bottom);
    const int render_margin =
        text_render_layout_utils::ResolveReadingScreenRenderBottomMarginForOrientation(
            orientation, 0, probe.margin.bottom, compact);
    struct Config { int px, spacing, rows0, rows1; bool found; };
    Config fit = {0, 0, 0, 0, false}, nofit = {0, 0, 0, 0, false};
    for (int px = 8; px <= 20; px++) {
      for (int spacing = 0; spacing <= 3; spacing++) {
        int rows0 = 0, rows1 = 0;
        MeasureRendererScreenRows(orientation, px, spacing, &rows0, &rows1);
        const int baseline = probe.margin.top + px + rows0 * (px + spacing);
        if (rows0 < 4 || rows1 < 4)
          continue;
        if (baseline <= physical - render_margin) {
          if (!fit.found)
            fit = {px, spacing, rows0, rows1, true};
        } else if (baseline <= physical) {
          // Beyond the clip, still on the physical screen: the paginator
          // would be overfilling into the HUD strip.
          if (!nofit.found)
            nofit = {px, spacing, rows0, rows1, true};
        }
      }
    }
    if (fit.found) {
      const ScreenBreakCaseResult r = RunScreenBreakCase(
          orientation, fit.px, fit.spacing, fit.rows0, fit.rows1);
      fprintf(stderr, "screen-break disagreement[inside clip]: orientation=%u "
              "px=%d ls=%d rows0=%d rows1=%d chars=%s drawn=%zu/%zu "
              "row_conflicts=%d geometry_violations=%d clipped=%d\n",
              orientation, fit.px, fit.spacing, fit.rows0, fit.rows1,
              r.chars_ok ? "ok" : "LOST", r.drawn, r.expected,
              r.row_conflicts, r.geometry, r.clipped);
      all_ok = all_ok && r.chars_ok && r.row_conflicts == 0 &&
               r.geometry == 0 && r.clipped == 0;
    } else {
      fprintf(stderr, "screen-break disagreement[inside clip]: orientation=%u "
              "N/A (no font size leaves room for an extra row inside the "
              "render clip)\n", orientation);
    }
    if (nofit.found) {
      // The row enters the HUD strip, so the renderer clips it. The paginator
      // must never produce such a row; the loss is recorded here, not hidden.
      const ScreenBreakCaseResult r = RunScreenBreakCase(
          orientation, nofit.px, nofit.spacing, nofit.rows0, nofit.rows1);
      fprintf(stderr, "screen-break disagreement[beyond clip]: orientation=%u "
              "px=%d ls=%d rows0=%d rows1=%d drawn=%zu/%zu (known residual) "
              "geometry_violations=%d\n", orientation, nofit.px, nofit.spacing,
              nofit.rows0, nofit.rows1, r.drawn, r.expected, r.geometry);
      all_ok = all_ok && r.drawn < r.expected && r.geometry == 0;
    } else {
      fprintf(stderr, "screen-break disagreement[beyond clip]: orientation=%u "
              "N/A (extra row never lands between the clip and the screen "
              "edge)\n", orientation);
    }
  }
  ExpectTrue("paginator rows keep their own rows inside the render clip; "
             "rows beyond it take the old path and never reach the HUD strip",
             all_ok);
}

std::string RaceWords(std::string *expected, int paragraph, int first, int count) {
  std::string html = "<html><body><p>";
  for (int w = first; w < first + count; w++) {
    char token[32];
    snprintf(token, sizeof(token), "w%02d%03d", paragraph, w);
    if (expected)
      *expected += token;
    html += token;
    html += ' ';
  }
  return html + "</p></body></html>";
}

// Parses `count` words with a bottom margin one text row too small, then the
// rest of the book with the real one. Returns the rendering of the whole book.
// With `probe`, only reports whether the short-margin chunk reached screen 1.
bool ParseWithOneRowOverfill(unsigned char orientation, int pixel_size,
                             int spacing, int count, bool probe, std::string *expected,
                             std::string *drawn, int *geometry,
                             int *clipped, bool *in_order) {
  TestCtx tc;
  tc.ctx.orientation = &orientation;
  tc.paragraph_spacing = 0;
  tc.text.SetPixelSize((u8)pixel_size);
  tc.text.linespacing = spacing;
  tc.text.display.width = 240;
  tc.text.landscape = orientation_utils::IsLandscape(orientation);
  tc.text.capture_rendered_text = true;
  u16 left = 0, right = 0;
  tc.text.screentop = &left;
  tc.text.screenbottom = &right;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  p.base_font_size_px = (u8)pixel_size;
  p.pen.y = tc.text.margin.top + tc.text.GetHeight();
  p.coalesce_text_segments = true;
  const int saved_bottom = tc.text.margin.bottom;
  tc.text.margin.bottom = saved_bottom - (tc.text.GetHeight() + tc.text.linespacing);
  ExpectTrue("short-margin chunk parses",
             xml_parse_utils::ParseXmlString(RaceWords(expected, 0, 0, count),
                                             MakeXmlOpts(&p)).ok);
  if (probe)
    return book.GetPageCount() > 0 && BufContains(book.GetPage(0)->GetBuffer(),
        book.GetPage(0)->GetLength(), TEXT_SCREEN_BREAK);
  tc.text.margin.bottom = saved_bottom;
  ExpectTrue("normal chunk parses",
             xml_parse_utils::ParseXmlString(RaceWords(expected, 1, 0, 600),
                                             MakeXmlOpts(&p)).ok);
  ExpectTrue("race fixture spans pages", book.GetPageCount() > 1);
  for (int page = 0; page < book.GetPageCount(); page++)
    book.GetPage(page)->Draw(&tc.text);
  *drawn = tc.text.rendered_ascii;
  std::string placed;
  for (const Text::RenderedGlyph &g : tc.text.rendered_glyphs)
    if (g.codepoint > 32)
      placed += (char)g.codepoint;
  *in_order = placed == *expected;
  // A clipped glyph is below its screen's margin; anything else out of bounds
  // is a fault.
  *geometry = 0;
  for (const Text::RenderedGlyph &g : tc.text.rendered_glyphs) {
    if (g.codepoint <= 32)
      continue;
    const bool on_left = g.screen == tc.text.screentop;
    if (g.x + g.width > tc.text.LogicalWidthFor(on_left) - tc.text.margin.right)
      (*geometry)++;
  }
  *clipped = tc.text.clipped_glyphs;
  return true;
}

// A row the paginator wrongly fits on the first screen (#198: it once read a
// bottom margin one text row too small) costs that row only. It is clipped where
// it stands; every other word keeps the row the paginator gave it, in order.
// Nothing changes the shared Text while a book is laid out any more, so this
// is a safety net, not an expected state.
void TestParserOneRowOverfillClipsOnlyThatRow() {
  bool all_ok = true;
  for (unsigned char orientation = 0; orientation < 3; orientation++) {
    int cases = 0, bad_cases = 0;
    for (int pixel_size : {12, 16, 20})
    for (int spacing : {0, 2}) {
      int count = 8, unused = 0;
      bool unused_order = false;
      while (count < 1000 &&
             !ParseWithOneRowOverfill(orientation, pixel_size, spacing, count,
                                      true, nullptr, nullptr, &unused, &unused,
                                      &unused_order))
        count += 2;
      ExpectTrue("short-margin chunk reaches the second screen", count < 1000);
      // Stop shortly after the break so only the first screen was decided
      // with the short margin.
      std::string expected, drawn;
      int geometry = 0, clipped = 0;
      bool in_order = false;
      ParseWithOneRowOverfill(orientation, pixel_size, spacing, count + 2,
                              false, &expected, &drawn, &geometry, &clipped,
                              &in_order);
      cases++;
      const int row_glyphs = (240 - 24) / 6;
      if (!in_order || geometry != 0 || clipped > row_glyphs ||
          drawn.size() + (size_t)clipped != expected.size()) {
        bad_cases++;
        fprintf(stderr, "one-row overfill: orientation=%u px=%d spacing=%d "
                "expected=%zu drawn=%zu clipped=%d in_order=%d "
                "geometry_violations=%d\n",
                orientation, pixel_size, spacing, expected.size(),
                drawn.size(), clipped, in_order ? 1 : 0, geometry);
      }
    }
    fprintf(stderr, "one-row overfill: orientation=%u cases=%d bad=%d\n",
            orientation, cases, bad_cases);
    all_ok = all_ok && bad_cases == 0;
  }
  ExpectTrue("one-row parser overfill clips that row and moves nothing else",
             all_ok);
}

void TestHrAtPageEdgeKeepsFollowingHeading() {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  tc.text.SetPixelSize(12);
  tc.text.capture_rendered_text = true;
  u16 left = 0, right = 0;
  tc.text.screentop = &left;
  tc.text.screenbottom = &right;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  p.pen.y = tc.text.margin.top + tc.text.GetHeight();
  p.coalesce_text_segments = true;

  std::string html = "<html><body>";
  std::string expected;
  for (int n = 0; n < 24; n++) {
    char token[16];
    snprintf(token, sizeof(token), "W%03d", n);
    html += "<p>";
    html += token;
    html += "</p>";
    expected += token;
  }
  html += "<hr/><p style='text-align:center'><strong>HEADER2013</strong>"
          "<br/><small>Subtitle</small></p><p>AFTERWORD</p></body></html>";
  expected += "HEADER2013SubtitleAFTERWORD";

  ExpectTrue("HR page-edge fixture parses",
             xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
  for (int page = 0; page < book.GetPageCount(); page++)
    book.GetPage(page)->Draw(&tc.text);
  ExpectTrue("HR page-edge heading and later text are drawn",
             tc.text.rendered_ascii == expected);
  ExpectIntEq("HR page-edge does not clip glyphs", tc.text.clipped_glyphs, 0);
}


void ExpectAlignedGlyphLines(Text &text, int alignment) {
  const std::vector<Text::RenderedGlyph> &glyphs = text.rendered_glyphs;
  ExpectTrue("aligned text was drawn", !glyphs.empty());
  for (size_t start = 0; start < glyphs.size();) {
    size_t end = start + 1;
    while (end < glyphs.size() && glyphs[end].y == glyphs[start].y &&
           glyphs[end].screen == glyphs[start].screen)
      end++;
    const int width = (int)(end - start) * text.GetAdvance('A');
    const int available = text.LogicalWidthFor(
        glyphs[start].screen == text.screentop) - text.margin.left -
        text.margin.right;
    const int offset = alignment == 1 ? (available - width) / 2
                                     : available - width;
    ExpectIntEq("every visual line uses its paragraph alignment",
                glyphs[start].x, text.margin.left + std::max(0, offset));
    start = end;
  }
}

void TestEmbeddedCssParagraphSpacing() {
  for (int margin_em : {1, 2}) {
    for (bool vertical : {false, true}) {
      for (bool horizontal : {false, true}) {
        TestCtx tc;
        tc.paragraph_spacing = 0;
        tc.publisher_block_margins = vertical;
        tc.publisher_horizontal_margins = horizontal;
        tc.text.capture_rendered_text = true;
        u16 left = 0, right = 0;
        tc.text.screentop = &left;
        tc.text.screenbottom = &right;
        Book book(tc.ctx);
        parsedata_t p = MakeParseData(tc, book);
        p.pen.y = tc.text.margin.top + tc.text.GetHeight();
        const std::string html = "<html><head><style>p{margin-top:" +
            std::to_string(margin_em) + "em;margin-bottom:" +
            std::to_string(margin_em) + "em;margin-left:2em;margin-right:2em}</style>"
            "</head><body><p>A</p><p>B</p></body></html>";
        for (const auto &sheet : epub_stylesheet_utils::ExtractHeadStylesheets(html))
          epub_css_class_map::ParseCssIntoClassMap(sheet.css.data(), sheet.css.size(),
                                                  &p.css_class_map);
        ExpectTrue("spacing XML parses",
                   xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
        ExpectIntEq("spacing stays on one page", book.GetPageCount(), 1);
        book.GetPage(0)->Draw(&tc.text);
        int ay = -1, by = -1;
        for (const auto &glyph : tc.text.rendered_glyphs) {
          if (glyph.codepoint == 'A') ay = glyph.y;
          if (glyph.codepoint == 'B') by = glyph.y;
        }
        ExpectTrue("both paragraphs drawn", ay >= 0 && by > ay);
        const int line_step = tc.text.GetHeight() + tc.text.linespacing;
        ExpectIntEq("CSS gap follows publisher spacing independently of sides",
                    by - ay, (vertical ? margin_em + 1 : 2) * line_step);
      }
    }
  }
}

void TestAdjacentDivsStartSeparateLines() {
  TestCtx tc;
  tc.paragraph_spacing = 0;
  tc.publisher_block_margins = true;
  tc.text.capture_rendered_text = true;
  u16 left = 0, right = 0;
  tc.text.screentop = &left;
  tc.text.screenbottom = &right;
  Book book(tc.ctx);
  parsedata_t p = MakeParseData(tc, book);
  p.pen.y = tc.text.margin.top + tc.text.GetHeight();
  p.coalesce_text_segments = true;
  const std::string html =
      "<html><head><style>.toc-title{display:block;margin-bottom:0}"
      ".toc-entry{display:block;margin-top:0}</style></head><body>"
      "<div class='toc-title'>Table of Contents</div>"
      "<div class='toc-entry'>Title Page</div></body></html>";
  for (const auto &sheet : epub_stylesheet_utils::ExtractHeadStylesheets(html))
    epub_css_class_map::ParseCssIntoClassMap(sheet.css.data(), sheet.css.size(),
                                            &p.css_class_map);
  ExpectTrue("adjacent divs parse",
             xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
  ExpectIntEq("adjacent divs stay on one page", book.GetPageCount(), 1);
  book.GetPage(0)->Draw(&tc.text);
  int first_y = -1, second_y = -1;
  for (const auto &glyph : tc.text.rendered_glyphs) {
    if (glyph.codepoint != 'T')
      continue;
    if (first_y < 0)
      first_y = glyph.y;
    else {
      second_y = glyph.y;
      break;
    }
  }
  ExpectTrue("both divs rendered", first_y >= 0 && second_y >= 0);
  ExpectTrue("adjacent divs begin on separate lines", second_y > first_y);
}

void TestAdjacentDivsAfterBandImageStartSeparateLines() {
  for (bool nested : {false, true}) {
    TestCtx tc;
    tc.paragraph_spacing = 0;
    tc.text.capture_rendered_text = true;
    u16 left = 0, right = 0;
    tc.text.screentop = &left;
    tc.text.screenbottom = &right;
    Book book(tc.ctx);
    parsedata_t p = MakeParseData(tc, book);
    p.pen.y = tc.text.margin.top + tc.text.GetHeight();
    p.coalesce_text_segments = true;

    InlineImageMetadata meta{};
    meta.ok = true;
    meta.width = 1200;
    meta.height = 55;
    InlineImageLayoutPlan plan{};
    plan.mode = INLINE_IMAGE_LAYOUT_BAND;
    plan.draw_width = 216;
    plan.draw_height = 10;
    plan.vertical_space_after_draw = 10;
    ConfigureBookInlineImageStub(meta, plan, true);

    std::string html = "<html><body><p><img src='separator.jpg'/></p>";
    if (nested)
      html += "<div>";
    html += "<div>Table of Contents</div><div>Title Page</div>";
    if (nested)
      html += "</div>";
    html += "</body></html>";
    ExpectTrue("divs after band image parse",
               xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
    for (int page = 0; page < book.GetPageCount(); page++)
      book.GetPage(page)->Draw(&tc.text);
    int first_y = -1, second_y = -1;
    for (const auto &glyph : tc.text.rendered_glyphs) {
      if (glyph.codepoint != 'T')
        continue;
      if (first_y < 0)
        first_y = glyph.y;
      else {
        second_y = glyph.y;
        break;
      }
    }
    ExpectTrue("both divs after band image rendered",
               first_y >= 0 && second_y >= 0);
    ExpectTrue("adjacent divs after band image begin on separate lines",
               second_y > first_y);
    ResetBookInlineImageStubState();
  }
}

void TestEmbeddedCssAlignedLines() {
  for (int alignment : {1, 2}) {
    TestCtx tc;
    tc.paragraph_spacing = 0;
    tc.text.capture_rendered_text = true;
    u16 left = 0, right = 0;
    tc.text.screentop = &left;
    tc.text.screenbottom = &right;
    Book book(tc.ctx);
    parsedata_t p = MakeParseData(tc, book);
    p.pen.y = tc.text.margin.top + tc.text.GetHeight();
    std::string html = "<html><head><style>.sample{text-align:";
    html += alignment == 1 ? "center" : "right";
    html += "}</style></head><body><p class='sample'>A<br/>BBB<br/>CC</p>"
            "<p class='sample'>";
    for (int i = 0; i < 500; ++i) html += "word ";
    html += "end</p></body></html>";
    const auto sheets = epub_stylesheet_utils::ExtractHeadStylesheets(html);
    for (const auto &sheet : sheets)
      epub_css_class_map::ParseCssIntoClassMap(sheet.css.data(), sheet.css.size(),
                                              &p.css_class_map);
    ExpectTrue("embedded CSS XML parses",
               xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
    ExpectTrue("embedded CSS text crosses pages", book.GetPageCount() > 1);
    for (int page = 0; page < book.GetPageCount(); ++page) {
      tc.text.rendered_glyphs.clear();
      book.GetPage(page)->Draw(&tc.text);
      ExpectAlignedGlyphLines(tc.text, alignment);
    }
  }
}

void TestXmlAlignedLines() {
  for (unsigned char orientation = 0; orientation < 3; orientation++) {
    for (int alignment : {1, 2}) {
      for (bool coalesced : {false, true}) {
        TestCtx tc;
        tc.ctx.orientation = &orientation;
        tc.paragraph_spacing = 0;
        tc.text.display.width = 240;
        tc.text.landscape = orientation_utils::IsLandscape(orientation);
        tc.text.capture_rendered_text = true;
        u16 left = 0, right = 0;
        tc.text.screentop = &left;
        tc.text.screenbottom = &right;
        Book book(tc.ctx);
        parsedata_t p = MakeParseData(tc, book);
        p.pen.y = tc.text.margin.top + tc.text.GetHeight();
        p.coalesce_text_segments = coalesced;
        std::string html = "<html><body><p style=\"text-align:";
        html += alignment == 1 ? "center" : "right";
        html += "\">A<br/><br/>BBB<br/>CC</p><p style=\"text-align:";
        html += alignment == 1 ? "center" : "right";
        html += "\">";
        for (int i = 0; i < 500; i++) html += "word ";
        html += "end</p></body></html>";
        ExpectTrue("aligned XML parses",
                   xml_parse_utils::ParseXmlString(html, MakeXmlOpts(&p)).ok);
        ExpectTrue("aligned paragraph crosses pages", book.GetPageCount() > 1);
        for (int page = 0; page < book.GetPageCount(); page++) {
          tc.text.rendered_glyphs.clear();
          book.GetPage(page)->Draw(&tc.text);
          ExpectAlignedGlyphLines(tc.text, alignment);
          if (page == 0) {
            ExpectIntEq("alignment preserves explicit blank lines",
                        tc.text.rendered_glyphs[1].y -
                            tc.text.rendered_glyphs[0].y,
                        2 * (tc.text.GetHeight() + tc.text.linespacing));
          }
        }
      }
    }
  }
}

} // namespace
