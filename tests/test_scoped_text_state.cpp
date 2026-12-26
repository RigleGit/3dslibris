#include "ui/scoped_text_state.h"

#include <cassert>
#include <cstdio>

static void Change(Text *ts) {
  ts->style = 4;
  ts->size = 10;
  ts->color = 2;
  ts->screen = ts->pixels + 1;
  ts->margin.left = ts->margin.right = ts->margin.bottom = 0;
  ts->wrap = false;
  ts->clip = true;
}

static void ExpectReaderState(const Text &ts) {
  assert(ts.style == 0 && ts.size == 12 && ts.color == 0);
  assert(ts.margin.left == 12 && ts.margin.right == 12);
  assert(ts.margin.bottom == 36);
  assert(ts.wrap && !ts.clip);
}

static bool LeaveEarly(Text *ts) {
  const ScopedTextState saved(ts);
  Change(ts);
  if (ts->size == 10)
    return true;
  ts->size = 99;
  return false;
}

int main() {
  Text ts;
  assert(LeaveEarly(&ts));
  ExpectReaderState(ts);
  assert(ts.screen == ts.pixels);
  {
    const ScopedTextState saved(&ts, ScopedTextState::LeaveScreen);
    Change(&ts);
  }
  ExpectReaderState(ts);
  assert(ts.screen == ts.pixels + 1);
  { const ScopedTextState nothing(nullptr); }
  puts("PASS: a view gives the reader's text settings back");
}
