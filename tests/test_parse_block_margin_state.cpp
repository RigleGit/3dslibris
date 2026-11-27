#include "parse.h"

#include <cstdio>
#include <cstdlib>
#include <string>

extern "C" {

XML_Size XMLCALL XML_GetCurrentLineNumber(XML_Parser) { return 0; }
XML_Size XMLCALL XML_GetCurrentColumnNumber(XML_Parser) { return 0; }
enum XML_Error XMLCALL XML_GetErrorCode(XML_Parser) { return XML_ERROR_NONE; }
const XML_LChar *XMLCALL XML_ErrorString(enum XML_Error) { return ""; }

}

namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

void ExpectEq(const char *label, int actual, int expected) {
  if (actual != expected) {
    Fail(std::string(label) + ": expected " + std::to_string(expected) +
         ", got " + std::to_string(actual));
  }
}

void TestParserResetDropsPendingSpacing() {
  parsedata_t p{};
  parse_init(&p);
  p.pending_block_break = true;
  p.pending_block_spacing_lf = 2;
  p.pending_block_spacing_from_css = true;
  p.pending_block_spacing_advance_ok = true;
  p.pending_block_spacing_suppress_only = true;
  p.current_screen_has_drawable_content = true;
  p.totalbytes = 1234;

  parse_init(&p);
  ExpectEq("reset block break", p.pending_block_break, false);
  ExpectEq("reset spacing lines", p.pending_block_spacing_lf, 0);
  ExpectEq("reset CSS spacing", p.pending_block_spacing_from_css, false);
  ExpectEq("reset spacing advance", p.pending_block_spacing_advance_ok, false);
  ExpectEq("reset suppress-only spacing", p.pending_block_spacing_suppress_only,
           false);
  ExpectEq("reset drawable content", p.current_screen_has_drawable_content, false);
  ExpectEq("reset input size", p.totalbytes, 0);
}

void TestBlockMarginStateInheritsAndRestores() {
  parsedata_t p{};
  parse_init(&p);

  ExpectEq("initial current left", parse_current_block_margin_left(&p), 0);
  ExpectEq("initial current right", parse_current_block_margin_right(&p), 0);

  parse_push(&p, TAG_BLOCKQUOTE);
  parse_set_current_block_margins(&p, 48, 24);
  ExpectEq("blockquote current left", parse_current_block_margin_left(&p), 48);
  ExpectEq("blockquote current right", parse_current_block_margin_right(&p), 24);
  ExpectEq("blockquote global left", p.block_margin_left, 48);
  ExpectEq("blockquote global right", p.block_margin_right, 24);

  parse_push(&p, TAG_P);
  ExpectEq("paragraph inherits left", parse_current_block_margin_left(&p), 48);
  ExpectEq("paragraph inherits right", parse_current_block_margin_right(&p), 24);

  parse_set_current_block_margins(&p, 64, 32);
  ExpectEq("paragraph updated left", parse_current_block_margin_left(&p), 64);
  ExpectEq("paragraph updated right", parse_current_block_margin_right(&p), 32);

  parse_pop(&p);
  ExpectEq("restore parent left", parse_current_block_margin_left(&p), 48);
  ExpectEq("restore parent right", parse_current_block_margin_right(&p), 24);
  ExpectEq("restore parent global left", p.block_margin_left, 48);
  ExpectEq("restore parent global right", p.block_margin_right, 24);

  parse_pop(&p);
  ExpectEq("restore root left", parse_current_block_margin_left(&p), 0);
  ExpectEq("restore root right", parse_current_block_margin_right(&p), 0);
  ExpectEq("restore root global left", p.block_margin_left, 0);
  ExpectEq("restore root global right", p.block_margin_right, 0);
}

} // namespace

// Regression (#189): per-depth font-size slots must not survive a pop, or an
// element that skips the CSS inline pass inherits its previous sibling's size.
void TestFontSizeSlotsClearedOnPushAndPop() {
  parsedata_t p{};
  parse_init(&p);
  parse_push(&p, TAG_BODY);
  parse_push(&p, TAG_DIV);
  const u8 depth = (u8)(p.stacksize - 1);
  p.style_font_size_stack[depth] = 10;
  p.style_font_size_restore_stack[depth] = 14;
  p.style_overline_stack[depth] = true;
  parse_pop(&p);
  ExpectEq("pop clears font size", p.style_font_size_stack[depth], 0);
  ExpectEq("pop clears font size restore", p.style_font_size_restore_stack[depth], 0);
  ExpectEq("pop clears overline", p.style_overline_stack[depth], 0);

  // A slot dirtied while the depth is unused must still be clean after push.
  p.style_font_size_stack[depth] = 10;
  p.style_font_size_restore_stack[depth] = 14;
  parse_push(&p, TAG_TABLE);
  ExpectEq("push clears font size", p.style_font_size_stack[depth], 0);
  ExpectEq("push clears font size restore", p.style_font_size_restore_stack[depth], 0);
}

int main() {
  TestParserResetDropsPendingSpacing();
  TestBlockMarginStateInheritsAndRestores();
  TestFontSizeSlotsClearedOnPushAndPop();
  return 0;
}
