#pragma once

#include <string>
#include <vector>

#include "app/frame_input.h"

class Text;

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

// HandleInput works on logical input: up/down and touch_raw_y follow the
// drawn page. Callers whose screen is drawn turned convert raw input first
// with ToLogicalInput.
Action HandleInput(const FrameInput &in, Scroll *scroll, TouchState *touch,
                   int line_h);

// Maps raw input to the logical axes of a screen drawn in `orientation`:
// touch_raw_x/y become logical x/y (touch_map_utils::MapRawTouch), and D-pad
// and Circle Pad direction bits are rotated like the library grid navigation
// (turned left: physical right = up; turned right: physical left = up).
// Landscape is unchanged. Other key bits are kept.
FrameInput ToLogicalInput(const FrameInput &in, unsigned char orientation);

const int kMaxVisibleRows = 11;

// Row pitch used by Draw (sets TEXT_STYLE_BROWSER at 11 px): glyph height plus
// the line gap. Pass this to HandleInput as line_h.
int LineHeight(Text *ts);

// Draws the boxed notice on the bottom screen (centred, red on white): the
// visible window of lines, up/down markers when the text scrolls, and a close
// hint footer. Uses TEXT_STYLE_BROWSER at 11 px; callers restore the size.
void Draw(Text *ts, const std::vector<std::string> &lines,
          const Scroll &scroll);

} // namespace notice_popup
