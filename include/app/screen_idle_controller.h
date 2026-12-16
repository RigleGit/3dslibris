#pragma once

#include <stdint.h>

#include "app/frame_input.h"

namespace screen_idle {

// Abstraction over the LCD service so the state machine is host-testable.
// All functions return true on success.
struct LcdOps {
  bool (*get_brightness)(uint32_t screen, uint32_t *raw, void *ctx);
  bool (*set_brightness)(uint32_t screen, uint32_t raw, void *ctx);
  bool (*set_backlight)(uint32_t screen, bool on, void *ctx);
  // Darkens the picture itself, for when the backlight is already low. May be
  // null. False from switching it on means the screen was left untouched.
  bool (*set_filter)(uint32_t screen, bool on, void *ctx);
  void *ctx;
};

enum State { kActive, kDimmed, kOff };

// GSPLCD_SCREEN_TOP / GSPLCD_SCREEN_BOTTOM values.
const uint32_t kScreenTop = 1;
const uint32_t kScreenBottom = 2;

// Raw brightness used while dimmed (capped: a dimmer saved level is kept). Task 5's console check may adjust it.
const uint32_t kDimRaw = 0x10;
// Below this kDimRaw cannot even halve the backlight, so dimming would go
// unnoticed: the picture filter is added.
const uint32_t kFilterBelowRaw = 2 * kDimRaw;

class Controller {
 public:
  explicit Controller(const LcdOps &ops);

  // 0 = Off. Restores the screens first if currently dimmed or off.
  void Configure(uint8_t dim_minutes, uint8_t off_minutes);

  // Returns an empty FrameInput (timestamp kept) while swallowing the input that woke the
  // screens (until the first frame without activity).
  FrameInput Filter(const FrameInput &in);

  // Back to Active with backlights on and saved brightness; no-op if Active.
  // A failed LCD call leaves the state unchanged and is retried from Filter
  // (or the next Restore); after a few attempts it gives up and goes Active.
  void Restore();

  void ResetTimer(uint64_t now_ms);
  State state() const { return state_; }
  // True when the screens are Active and no wake input is being swallowed.
  // Code that reads input outside Filter (analog pan) must check this.
  bool AcceptsInput() const { return state_ == kActive && !swallowing_; }

 private:
  void EnterDim();
  void EnterFilter();
  void EnterOff();

  LcdOps ops_;
  State state_;
  uint8_t dim_min_;
  uint8_t off_min_;
  bool timer_started_;
  uint64_t last_activity_ms_;
  bool swallowing_;
  bool dim_tried_;
  bool saved_valid_;
  uint32_t saved_[2];
  bool filtered_[2];
  // Restore progress: set while a power-on or brightness call still has to be
  // confirmed; indexed 0 = top, 1 = bottom.
  bool restoring_;
  uint8_t restore_attempts_;
  bool pending_backlight_[2];
  bool pending_brightness_[2];
  bool pending_filter_[2];
};

// ARM-only platform glue (source/app/screen_idle_lcd.cpp).
LcdOps MakeGspLcdOps();
// gspLcdInit + creates the single Controller. Instance() stays nullptr if
// gspLcdInit fails; callers treat nullptr as "feature off".
void InitPlatform();
// Restore() then gspLcdExit().
void ExitPlatform();
Controller *Instance();

// Circle Pad / C-Stick positions are read directly, outside Filter: gate them
// with this so analog input neither pans while dimmed/off nor while the wake
// input is being swallowed. True when the feature is off (no Instance).
inline bool AcceptsAnalogInput() {
  Controller *c = Instance();
  return !c || c->AcceptsInput();
}

}  // namespace screen_idle
