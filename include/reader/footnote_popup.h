/*
    3dslibris - footnote_popup.h

    Footnote overlay for the reflow reader. State plus drawing only; input
    routing lives in reflow_reader_input.cpp. The overlay covers the reading
    screen that does NOT hold the followed link.
*/

#pragma once

#include <stdint.h>
#include <vector>

#include "reader/footnote_utils.h"

class Text;
class Book;

namespace footnote_popup {

struct State {
  State() : open(false), owner(0), scroll(0), visible_lines(1),
            link_screen_index(0), target_page(0) {}
  bool open;
  const Book *owner;
  std::vector<uint32_t> text;
  std::vector<footnote_utils::LineSpan> lines;
  int scroll;
  int visible_lines;
  uint8_t link_screen_index; // reading screen (0 first, 1 second) of the link
  uint16_t target_page;      // where "go to note" jumps
};

// Wraps the text for the overlay screen and resets scrolling.
void Layout(State *s, Text *ts, unsigned char orientation);
void Scroll(State *s, int delta_lines);
void Draw(Text *ts, const State &s, unsigned char orientation);

} // namespace footnote_popup
