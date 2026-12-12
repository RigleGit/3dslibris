#include "ui/notice_popup.h"

#include <3ds.h>

namespace notice_popup {

static const int kDragThresholdPx = 6;

std::vector<std::string> Wrap(const std::string &text, int max_width,
                              MeasureFn measure, void *ctx) {
  std::vector<std::string> lines;
  size_t pos = 0;
  while (true) {
    size_t nl = text.find('\n', pos);
    std::string para =
        text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    if (para.empty()) {
      lines.push_back("");
    } else {
      std::string cur;
      size_t i = 0;
      while (i < para.size()) {
        while (i < para.size() && para[i] == ' ')
          ++i;
        if (i >= para.size())
          break;
        size_t j = i;
        while (j < para.size() && para[j] != ' ')
          ++j;
        std::string word = para.substr(i, j - i);
        i = j;
        if (cur.empty()) {
          cur = word;
        } else {
          std::string trial = cur + " " + word;
          if (measure(trial.c_str(), ctx) <= max_width) {
            cur = trial;
          } else {
            lines.push_back(cur);
            cur = word;
          }
        }
      }
      if (!cur.empty())
        lines.push_back(cur);
    }
    if (nl == std::string::npos)
      break;
    pos = nl + 1;
  }
  return lines;
}

void Scroll::Reset(int total_lines, int visible_rows) {
  total = total_lines < 0 ? 0 : total_lines;
  visible = visible_rows < 0 ? 0 : visible_rows;
  first = 0;
}

bool Scroll::By(int delta) {
  int max_first = total > visible ? total - visible : 0;
  int next = first + delta;
  if (next < 0)
    next = 0;
  if (next > max_first)
    next = max_first;
  bool changed = next != first;
  first = next;
  return changed;
}

bool Scroll::CanUp() const { return first > 0; }
bool Scroll::CanDown() const { return first + visible < total; }

Action HandleInput(const FrameInput &in, Scroll *scroll, TouchState *touch,
                   int line_h) {
  if (in.keys_down & (KEY_A | KEY_B))
    return kClose;
  if (in.keys_down & (KEY_DUP | KEY_CPAD_UP))
    return scroll->By(-1) ? kScrolled : kNone;
  if (in.keys_down & (KEY_DDOWN | KEY_CPAD_DOWN))
    return scroll->By(+1) ? kScrolled : kNone;

  if (in.touch_active) {
    int y = in.touch_raw_y;
    if (!touch->down) {
      touch->down = true;
      touch->start_y = touch->last_y = y;
      touch->dragged = false;
      return kNone;
    }
    if (!touch->dragged) {
      int d = y - touch->start_y;
      if (d < 0)
        d = -d;
      if (d >= kDragThresholdPx)
        touch->dragged = true;
    }
    if (touch->dragged && line_h > 0) {
      int steps = (touch->last_y - y) / line_h; // finger up -> content down
      if (steps != 0) {
        touch->last_y -= steps * line_h;
        return scroll->By(steps) ? kScrolled : kNone;
      }
    }
    return kNone;
  }

  if (touch->down) {
    bool tap = !touch->dragged;
    *touch = TouchState();
    return tap ? kClose : kNone;
  }
  return kNone;
}

} // namespace notice_popup
