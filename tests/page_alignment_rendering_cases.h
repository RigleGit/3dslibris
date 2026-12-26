#pragma once

// These tests exercise Page::Draw, with the Text spy counting real measurement
// requests as well as ordinary glyph drawing. No cache internals are exposed.
void TestPageAlignmentRedrawMeasurements() {
  for (unsigned char orientation = 0; orientation < 3; ++orientation) {
    Text text;
    text.capture_rendered_text = true;
    text.landscape = orientation == 2;
    text.display.width = 240;
    std::vector<u16> left(400 * 400), right(400 * 400);
    text.screentop = left.data();
    text.screenbottom = right.data();
    BookContext ctx;
    ctx.text = &text;
    ctx.orientation = &orientation;
    Book book(ctx);
    Page page(&book);
    const u32 tokens[] = {
        TEXT_PARAGRAPH_CENTER, TEXT_LINE_START_X, 48,
        'A', TEXT_BOLD_ON, 'B', TEXT_ITALIC_ON, 'C',
        TEXT_MONO_ON, 'D', TEXT_BOLD_OFF, TEXT_ITALIC_OFF, 'E',
        TEXT_MONO_OFF, '\n', TEXT_PARAGRAPH_RIGHT, TEXT_FONT_SIZE, 28,
        TEXT_LINK_START, 1, 'X', 'Y', TEXT_LINK_END,
        TEXT_FONT_SIZE, 14, '\n', TEXT_SCREEN_BREAK, TEXT_PARAGRAPH_CENTER,
        TEXT_SUPERSCRIPT_ON, '2', TEXT_SUPERSCRIPT_OFF, 'F', '\n',
        TEXT_SUBSCRIPT_ON, '3', TEXT_SUBSCRIPT_OFF, 'G'};
    page.SetBuffer(tokens, sizeof(tokens) / sizeof(tokens[0]));
    unsigned cold_calls = 0;
    for (int draw = 0; draw < 2; ++draw) {
      text.rendered_glyphs.clear();
      text.advance_calls = 0;
      page.Draw(&text);
      test::ExpectEqU("mixed aligned text retains every glyph", text.rendered_glyphs.size(), 11);
      // The first line is 5 * 8px; both paragraph modes use the base margins,
      // even when a publisher supplied a different TEXT_LINE_START_X.
      const int first_width = orientation == 2 ? 400 : 240;
      const int center_start = orientation == 2 ? 180 : 100;
      for (size_t glyph = 0; glyph < 5; ++glyph)
        test::ExpectEq("centered fragments share one line", text.rendered_glyphs[glyph].x,
                       center_start + (int)glyph * 8);
      test::ExpectEq("right alignment measures active font size",
                     text.rendered_glyphs[5].x, first_width - 12 - 32);
      test::ExpectEq("right aligned second glyph follows first",
                     text.rendered_glyphs[6].x, first_width - 12 - 16);
      test::ExpectEq("superscript keeps smaller glyph size", text.rendered_glyphs[7].width, 5);
      test::ExpectEq("superscript restores following font size", text.rendered_glyphs[8].width, 8);
      test::ExpectEq("subscript keeps smaller glyph size", text.rendered_glyphs[9].width, 5);
      test::ExpectEq("subscript restores following font size", text.rendered_glyphs[10].width, 8);
      test::ExpectTrue("script lines move to second reading screen",
                       text.rendered_glyphs[7].screen ==
                           (orientation == 1 ? text.screentop : text.screenbottom));
      if (draw == 0)
        cold_calls = text.advance_calls;
      else
        test::ExpectEqU("redraw skips eleven alignment glyph measurements",
                        cold_calls - text.advance_calls, 11);
    }
  }
}

// A line can wrap right after a script opens ("log" / subscript "10"). The
// paginator counts a full line there, so the drawn line must be as tall.
void TestLineBreakInsideScriptKeepsLineHeight() {
  const u32 scripts[][2] = {{TEXT_SUBSCRIPT_ON, TEXT_SUBSCRIPT_OFF},
                            {TEXT_SUPERSCRIPT_ON, TEXT_SUPERSCRIPT_OFF}};
  const u32 breaks[] = {'\n', TEXT_SCREEN_BREAK};
  for (const auto &script : scripts) {
    for (u32 brk : breaks) {
      Text text;
      text.capture_rendered_text = true;
      text.display.width = 240;
      std::vector<u16> left(400 * 400), right(400 * 400);
      text.screentop = left.data();
      text.screenbottom = right.data();
      BookContext ctx;
      ctx.text = &text;
      Book book(ctx);
      Page page(&book);
      const u32 inside[] = {'A', script[0], brk, '1', script[1], 'B'};
      const u32 outside[] = {'A', brk, script[0], '1', script[1], 'B'};
      page.SetBuffer(outside, 6);
      page.Draw(&text);
      test::ExpectEqU("reference draws every glyph",
                      text.rendered_glyphs.size(), 3);
      const int script_y = text.rendered_glyphs[1].y;
      const int base_y = text.rendered_glyphs[2].y;
      text.rendered_glyphs.clear();
      page.SetBuffer(inside, 6);
      page.Draw(&text);
      test::ExpectEqU("wrapped script draws every glyph",
                      text.rendered_glyphs.size(), 3);
      test::ExpectEq("wrapped script sits on a full line",
                     text.rendered_glyphs[1].y, script_y);
      test::ExpectEq("text after a wrapped script sits on a full line",
                     text.rendered_glyphs[2].y, base_y);
      test::ExpectEq("wrapped script stays small",
                     text.rendered_glyphs[1].width, 5);
    }
  }
}

// The paginator decides what each screen holds; drawing only follows its mark.
// A screen with more rows than expected must not push rows onto the next one.
void TestOnlyScreenBreakChangesScreen() {
  for (unsigned char orientation = 0; orientation < 3; ++orientation) {
    Text text;
    text.capture_rendered_text = true;
    text.landscape = orientation == 2;
    text.display.width = 240;
    std::vector<u16> left(400 * 400), right(400 * 400);
    text.screentop = left.data();
    text.screenbottom = right.data();
    BookContext ctx;
    ctx.text = &text;
    ctx.orientation = &orientation;
    Book book(ctx);
    Page page(&book);
    std::vector<u32> tokens;
    const size_t rows = 60;
    for (size_t i = 0; i < rows; ++i) {
      tokens.push_back('a');
      tokens.push_back('\n');
    }
    tokens.push_back(TEXT_SCREEN_BREAK);
    for (size_t i = 0; i < rows; ++i) {
      tokens.push_back('b');
      tokens.push_back('\n');
    }
    page.SetBuffer(tokens.data(), (int)tokens.size());
    page.Draw(&text);
    u16 *first = orientation == 1 ? text.screenbottom : text.screentop;
    test::ExpectEqU("no row is dropped", text.rendered_glyphs.size(), 2 * rows);
    for (size_t i = 0; i < 2 * rows; ++i)
      test::ExpectTrue("rows stay on the paginator's screen",
                       (text.rendered_glyphs[i].screen == first) == (i < rows));
    test::ExpectEq("the second screen starts at its top",
                   text.rendered_glyphs[rows].y, text.rendered_glyphs[0].y);
  }
}

void TestPageAlignmentCacheInvalidation() {
  Text text;
  text.capture_rendered_text = true;
  text.display.width = 240;
  u16 left = 0, right = 0;
  text.screentop = &left;
  text.screenbottom = &right;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  Page page(&book);
  const u32 tokens[] = {TEXT_PARAGRAPH_CENTER, 'A', 'B'};
  page.SetBuffer(tokens, 3);
  page.Draw(&text);

  // Coordinates must be recomputed from the current content box on a warm
  // redraw; a stored start_x would retain the old viewport or margins.
  text.rendered_glyphs.clear();
  text.display.width = 320;
  text.margin.left = 20;
  text.margin.right = 40;
  page.Draw(&text);
  test::ExpectEq("cached width follows changed screen and margins",
                 text.rendered_glyphs[0].x, 142);
  text.SetPixelSize(28);
  text.rendered_glyphs.clear();
  page.Draw(&text);
  test::ExpectEq("font size changes invalidate measured line width",
                 text.rendered_glyphs[0].x, 134);

  text.advance_calls = 0;
  page.Draw(&text);
  const unsigned warm_calls = text.advance_calls;
  text.SetFontFile("replacement.ttf", TEXT_STYLE_REGULAR);
  text.advance_calls = 0;
  page.Draw(&text);
  test::ExpectEqU("font replacement remeasures the line",
                  text.advance_calls - warm_calls, 2);
  book.SetLayoutRevision(book.GetLayoutRevision() + 1);
  text.advance_calls = 0;
  page.Draw(&text);
  test::ExpectEqU("layout revision remeasures the line",
                  text.advance_calls - warm_calls, 2);

  // Reusing the same Page and allocation must not reuse the old text width.
  const u32 replacement[] = {TEXT_PARAGRAPH_CENTER, 'Z'};
  page.SetBuffer(replacement, 2);
  text.rendered_glyphs.clear();
  page.Draw(&text);
  test::ExpectEq("SetBuffer invalidates measurements on reused Page",
                 text.rendered_glyphs[0].x, 142);
  page.FreeBuffer();
  page_buffer_utils::OwnedPageBuffer owned;
  owned.codepoints.assign(tokens, tokens + 3);
  page.AdoptBuffer(&owned);
  text.rendered_glyphs.clear();
  page.Draw(&text);
  test::ExpectEq("AdoptBuffer supports legacy pages without alignment coordinates",
                 text.rendered_glyphs[0].x, 134);

  Page other(&book);
  other.SetBuffer(tokens, 3);
  other.Draw(&text);
  text.advance_calls = 0;
  page.Draw(&text);
  test::ExpectEqU("returning from another page remeasures evicted widths",
                  text.advance_calls - warm_calls, 2);
}

void TestPageJustifyRendering() {
  Text text;
  text.capture_rendered_text = true;
  text.display.width = 240;
  std::vector<u16> left(400 * 400), right(400 * 400);
  text.screentop = left.data();
  text.screenbottom = right.data();
  text.margin.left = 10;
  text.margin.right = 10;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);

  // Four 6-letter words and three spaces measure 216px (8px per glyph). The
  // parser's right edge is 228, so two pixels go to the first two gaps.
  const u32 line[] = {'a','a','a','a','a','a',' ','b','b','b','b','b','b',' ',
                      'c','c','c','c','c','c',' ','d','d','d','d','d','d'};
  auto draw = [&](u32 marker, bool soft_wrap, bool second_line) {
    std::vector<u32> tokens;
    tokens.push_back(marker);
    tokens.insert(tokens.end(), line, line + sizeof(line) / sizeof(line[0]));
    if (soft_wrap)
      tokens.push_back(TEXT_SOFT_WRAP);
    tokens.push_back('\n');
    if (second_line) {
      const u32 tail[] = {'e', 'e', ' ', 'f', 'f', '\n'};
      tokens.insert(tokens.end(), tail, tail + 6);
    }
    Page page(&book);
    page.SetBuffer(tokens.data(), tokens.size());
    text.rendered_glyphs.clear();
    page.Draw(&text);
  };
  auto x_of = [&](size_t glyph) { return text.rendered_glyphs[glyph].x; };

  draw(TEXT_PARAGRAPH_JUSTIFY, true, true);
  test::ExpectEq("justified line starts at the margin", x_of(0), 10);
  test::ExpectEq("first gap grows by the remainder pixel", x_of(7), 10 + 56 + 1);
  test::ExpectEq("second gap grows by the remainder pixel", x_of(14), 10 + 112 + 2);
  test::ExpectEq("third gap keeps its natural width", x_of(21), 10 + 168 + 2);
  test::ExpectEq("last glyph reaches the right edge exactly",
                 x_of(26) + 8, 240 - 10 - 2);
  // The line after the soft wrap ends the paragraph: natural spacing.
  test::ExpectEq("last line of a paragraph is not stretched", x_of(27), 10);
  test::ExpectEq("last line word spacing is natural", x_of(30), 10 + 24 + 0);

  draw(TEXT_PARAGRAPH_JUSTIFY, false, false);
  test::ExpectEq("a line closed by a hard linefeed is not stretched", x_of(7), 10 + 56);
  draw(TEXT_PARAGRAPH_LEFT, true, false);
  test::ExpectEq("left aligned paragraphs ignore the soft wrap marker", x_of(7), 10 + 56);
  draw(TEXT_PARAGRAPH_CENTER, true, false);
  test::ExpectEq("centered paragraphs ignore the soft wrap marker",
                 x_of(0), 10 + (240 - 20 - 216) / 2);
}
