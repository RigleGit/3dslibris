#include "ui/notice_popup.h"

#include <3ds.h>
#include <algorithm>

#include "shared/color_utils.h"
#include "shared/orientation_utils.h"
#include "shared/screen_dimensions.h"
#include "ui/text.h"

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

namespace {

struct DirBits {
  uint32_t up, down, left, right;
};

// Rotates one group of direction bits (D-pad or Circle Pad) from physical to
// logical directions. Matches LibraryController::browser_handleevent's
// map_grid_nav.
uint32_t RotateDirs(uint32_t keys, const DirBits &b, unsigned char orientation) {
  const uint32_t mask = b.up | b.down | b.left | b.right;
  const uint32_t phys = keys & mask;
  uint32_t out = keys & ~mask;
  if (orientation_utils::IsTurnedRight(orientation)) {
    if (phys & b.down) out |= b.left;
    if (phys & b.up) out |= b.right;
    if (phys & b.left) out |= b.up;
    if (phys & b.right) out |= b.down;
  } else {
    if (phys & b.down) out |= b.right;
    if (phys & b.up) out |= b.left;
    if (phys & b.left) out |= b.down;
    if (phys & b.right) out |= b.up;
  }
  return out;
}

uint32_t RotateKeys(uint32_t keys, unsigned char orientation) {
  static const DirBits kDpad = {KEY_DUP, KEY_DDOWN, KEY_DLEFT, KEY_DRIGHT};
  static const DirBits kCpad = {KEY_CPAD_UP, KEY_CPAD_DOWN, KEY_CPAD_LEFT,
                                KEY_CPAD_RIGHT};
  return RotateDirs(RotateDirs(keys, kDpad, orientation), kCpad, orientation);
}

} // namespace

FrameInput ToLogicalInput(const FrameInput &in, unsigned char orientation) {
  if (orientation_utils::IsLandscape(orientation))
    return in;
  FrameInput out = in;
  out.keys_down = RotateKeys(in.keys_down, orientation);
  out.keys_held = RotateKeys(in.keys_held, orientation);
  if (in.touch_active) {
    const touch_map_utils::TouchPoint p = in.MapTouch(orientation);
    out.touch_raw_x = p.x;
    out.touch_raw_y = p.y;
  }
  return out;
}

static const int kLineGap = 2;

int LineHeight(Text *ts) {
  ts->SetStyle(TEXT_STYLE_BROWSER);
  ts->SetPixelSize(11);
  return ts->GetHeight() + kLineGap;
}

void Draw(Text *ts, const std::vector<std::string> &lines,
          const Scroll &scroll) {
  static const u16 kNoticeColor = RGB565FromU8(188.0f, 36.0f, 36.0f);
  static const u16 kNoticeBg = RGB565FromU8(255.0f, 255.0f, 255.0f);
  static const char *kFooter = "Tap or press A to close";
  const int pad_x = 6, pad_y = 4, line_gap = kLineGap;
  if (lines.empty())
    return;
  ts->SetScreen(ts->screenbottom);
  ts->SetStyle(TEXT_STYLE_BROWSER);
  ts->SetPixelSize(11);

  const int first = scroll.first < 0 ? 0 : scroll.first;
  int last = first + kMaxVisibleRows;
  if (last > (int)lines.size())
    last = (int)lines.size();
  const int rows = last - first;
  const int count = rows + 2; // blank separator + footer
  const int line_h = ts->GetHeight();

  // Width follows the whole text so the box does not resize while scrolling.
  int text_w = ts->GetStringAdvance(kFooter);
  for (size_t i = 0; i < lines.size(); ++i)
    text_w = std::max(text_w, ts->GetStringAdvance(lines[i].c_str()));
  const int marker_room = (int)lines.size() > kMaxVisibleRows ? 12 : 0;
  // A very long unbreakable line must not push the box off screen: clamp the
  // width so box_x stays >= 0 and the right edge stays on the last column.
  const int box_w =
      std::min(text_w + pad_x * 2 + marker_room * 2,
               screen_dims::kBottomScreenWidthPx - 1);
  const int box_h = count * line_h + (count - 1) * line_gap + pad_y * 2;
  const int box_x = std::max(0, (screen_dims::kBottomScreenWidthPx - box_w) / 2);
  const int box_y = (screen_dims::kBottomScreenHeightPx - box_h) / 2;
  ts->FillRect((u16)box_x, (u16)box_y, (u16)(box_x + box_w),
               (u16)(box_y + box_h), kNoticeBg);
  ts->DrawRect((u16)box_x, (u16)box_y, (u16)(box_x + box_w),
               (u16)(box_y + box_h), kNoticeColor);
  ts->SetTextColorOverride(kNoticeColor);
  for (int i = 0; i < rows; ++i) {
    const std::string &l = lines[first + i];
    const int w = ts->GetStringAdvance(l.c_str());
    ts->SetPen((u16)(box_x + std::max(pad_x, (box_w - w) / 2)),
               (u16)(box_y + pad_y + line_h * (i + 1) + line_gap * i));
    ts->PrintString(l.c_str());
  }
  const int fw = ts->GetStringAdvance(kFooter);
  ts->SetPen((u16)(box_x + std::max(pad_x, (box_w - fw) / 2)),
             (u16)(box_y + pad_y + line_h * count + line_gap * (count - 1)));
  ts->PrintString(kFooter);

  // Scroll markers sit in the right padding of the first and last rows.
  const char *up = "\xE2\x96\xB2";
  const char *down = "\xE2\x96\xBC";
  if (scroll.CanUp()) {
    ts->SetPen((u16)(box_x + box_w - pad_x - ts->GetStringAdvance(up)),
               (u16)(box_y + pad_y + line_h));
    ts->PrintString(up);
  }
  if (scroll.CanDown() && rows > 0) {
    ts->SetPen((u16)(box_x + box_w - pad_x - ts->GetStringAdvance(down)),
               (u16)(box_y + pad_y + line_h * rows + line_gap * (rows - 1)));
    ts->PrintString(down);
  }
  ts->ClearTextColorOverride();
}

} // namespace notice_popup
