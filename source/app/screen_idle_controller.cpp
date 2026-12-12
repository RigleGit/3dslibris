#include "app/screen_idle_controller.h"

namespace screen_idle {

namespace {
const uint64_t kMinuteMs = 60000;
}

Controller::Controller(const LcdOps &ops)
    : ops_(ops), state_(kActive), dim_min_(3), off_min_(10),
      timer_started_(false), last_activity_ms_(0), swallowing_(false),
      dim_tried_(false), saved_valid_(false) {
  saved_[0] = saved_[1] = 0;
}

void Controller::Configure(uint8_t dim_minutes, uint8_t off_minutes) {
  Restore();
  dim_min_ = dim_minutes;
  off_min_ = off_minutes;
  dim_tried_ = false;
}

void Controller::ResetTimer(uint64_t now_ms) {
  timer_started_ = true;
  last_activity_ms_ = now_ms;
  dim_tried_ = false;
}

void Controller::EnterDim() {
  dim_tried_ = true;
  uint32_t top = 0, bottom = 0;
  if (!ops_.get_brightness(kScreenTop, &top, ops_.ctx) || top == 0 ||
      !ops_.get_brightness(kScreenBottom, &bottom, ops_.ctx) || bottom == 0)
    return;  // unknown brightness: do not dim
  saved_[0] = top;
  saved_[1] = bottom;
  saved_valid_ = true;
  // Never brighten a screen that is already below the dim level.
  ops_.set_brightness(kScreenTop, top < kDimRaw ? top : kDimRaw, ops_.ctx);
  ops_.set_brightness(kScreenBottom, bottom < kDimRaw ? bottom : kDimRaw,
                      ops_.ctx);
  state_ = kDimmed;
}

void Controller::EnterOff() {
  ops_.set_backlight(kScreenTop, false, ops_.ctx);
  ops_.set_backlight(kScreenBottom, false, ops_.ctx);
  state_ = kOff;
}

void Controller::Restore() {
  if (state_ == kActive) return;
  if (state_ == kOff) {
    ops_.set_backlight(kScreenTop, true, ops_.ctx);
    ops_.set_backlight(kScreenBottom, true, ops_.ctx);
  }
  if (saved_valid_) {
    ops_.set_brightness(kScreenTop, saved_[0], ops_.ctx);
    ops_.set_brightness(kScreenBottom, saved_[1], ops_.ctx);
  }
  saved_valid_ = false;
  state_ = kActive;
  dim_tried_ = false;
}

FrameInput Controller::Filter(const FrameInput &in) {
  const uint64_t now = in.timestamp_ms;
  if (!timer_started_) ResetTimer(now);

  const FrameInput swallowed(0, 0, false, 0, 0, now);
  const bool activity = in.keys_down != 0 || in.keys_held != 0 || in.touch_active;

  if (swallowing_) {
    if (activity) return swallowed;
    swallowing_ = false;
    ResetTimer(now);
    return swallowed;
  }

  if (activity) {
    if (state_ != kActive) {
      Restore();
      swallowing_ = true;
      ResetTimer(now);
      return swallowed;
    }
    ResetTimer(now);
    return in;
  }

  const uint64_t idle = now >= last_activity_ms_ ? now - last_activity_ms_ : 0;
  if (state_ != kOff && off_min_ > 0 && idle >= off_min_ * kMinuteMs) {
    EnterOff();
  } else if (state_ == kActive && !dim_tried_ && dim_min_ > 0 &&
             (off_min_ == 0 || dim_min_ < off_min_) &&
             idle >= dim_min_ * kMinuteMs) {
    EnterDim();
  }
  return in;
}

}  // namespace screen_idle
