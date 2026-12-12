#pragma once

#include <string>
#include <vector>

#include "app/frame_input.h"

namespace notice_popup {

typedef int (*MeasureFn)(const char *text, void *ctx);

// Splits on '\n' (kept as paragraph breaks, "" for blank lines) and
// word-wraps each paragraph to max_width. A word wider than max_width stays
// on its own line.
std::vector<std::string> Wrap(const std::string &text, int max_width,
                              MeasureFn measure, void *ctx);

struct Scroll {
  int total = 0, visible = 0, first = 0;
  void Reset(int total_lines, int visible_rows);
  bool By(int delta); // clamps; returns whether first changed
  bool CanUp() const;
  bool CanDown() const;
};

struct TouchState {
  bool down = false;
  int start_y = 0, last_y = 0;
  bool dragged = false;
};

enum Action { kNone, kScrolled, kClose };

Action HandleInput(const FrameInput &in, Scroll *scroll, TouchState *touch,
                   int line_h);

} // namespace notice_popup
