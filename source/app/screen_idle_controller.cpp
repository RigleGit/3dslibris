#include "app/screen_idle_controller.h"

namespace screen_idle {

namespace {
const uint64_t kMinuteMs = 60000;
// Restore attempts (including the first) before accepting input anyway.
const uint8_t kMaxRestoreAttempts = 3;
}

Controller::Controller(const LcdOps &ops)
    : ops_(ops), state_(kActive), dim_min_(3), off_min_(10),
      timer_started_(false), last_activity_ms_(0), swallowing_(false),
      dim_tried_(false), saved_valid_(false), restoring_(false),
      restore_attempts_(0) {
  saved_[0] = saved_[1] = 0;
  for (int i = 0; i < 2; i++)
    filtered_[i] = pending_backlight_[i] = pending_brightness_[i] =
        pending_filter_[i] = false;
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
      !ops_.get_brightness(kScreenBottom, &bottom, ops_.ctx) || bottom == 0) {
    // Unknown brightness could not be put back: only the picture can dim.
    EnterFilter();
    if (filtered_[0] || filtered_[1]) state_ = kDimmed;
    return;
  }
  saved_[0] = top;
  saved_[1] = bottom;
  saved_valid_ = true;
  // Never brighten a screen that is already below the dim level.
  ops_.set_brightness(kScreenTop, top < kDimRaw ? top : kDimRaw, ops_.ctx);
  ops_.set_brightness(kScreenBottom, bottom < kDimRaw ? bottom : kDimRaw,
                      ops_.ctx);
  // Both or neither: the two screens must keep matching.
  if (top < kFilterBelowRaw || bottom < kFilterBelowRaw) EnterFilter();
  state_ = kDimmed;
}

void Controller::EnterFilter() {
  if (!ops_.set_filter) return;
  filtered_[0] = ops_.set_filter(kScreenTop, true, ops_.ctx);
  filtered_[1] = ops_.set_filter(kScreenBottom, true, ops_.ctx);
}

void Controller::EnterOff() {
  ops_.set_backlight(kScreenTop, false, ops_.ctx);
  ops_.set_backlight(kScreenBottom, false, ops_.ctx);
  state_ = kOff;
}

void Controller::Restore() {
  if (state_ == kActive) return;
  if (!restoring_) {
    restoring_ = true;
    restore_attempts_ = 0;
    for (int i = 0; i < 2; i++) {
      pending_backlight_[i] = state_ == kOff;
      pending_brightness_[i] = saved_valid_;
      pending_filter_[i] = filtered_[i];
    }
  }
  restore_attempts_++;
  // Only what is still pending is retried; saved_ stays until confirmed.
  // The filter goes first, so the backlight never shows a darkened picture.
  for (int i = 0; i < 2; i++) {
    const uint32_t screen = i == 0 ? kScreenTop : kScreenBottom;
    if (pending_filter_[i] && ops_.set_filter(screen, false, ops_.ctx))
      pending_filter_[i] = false;
  }
  for (int i = 0; i < 2; i++) {
    const uint32_t screen = i == 0 ? kScreenTop : kScreenBottom;
    if (pending_backlight_[i] &&
        ops_.set_backlight(screen, true, ops_.ctx))
      pending_backlight_[i] = false;
  }
  for (int i = 0; i < 2; i++) {
    const uint32_t screen = i == 0 ? kScreenTop : kScreenBottom;
    if (pending_brightness_[i] &&
        ops_.set_brightness(screen, saved_[i], ops_.ctx))
      pending_brightness_[i] = false;
  }
  const bool pending = pending_backlight_[0] || pending_backlight_[1] ||
                       pending_brightness_[0] || pending_brightness_[1] ||
                       pending_filter_[0] || pending_filter_[1];
  if (pending && restore_attempts_ < kMaxRestoreAttempts) return;
  // Done, or out of attempts: never keep the UI blocked forever.
  for (int i = 0; i < 2; i++)
    filtered_[i] = pending_backlight_[i] = pending_brightness_[i] =
        pending_filter_[i] = false;
  restoring_ = false;
  saved_valid_ = false;
  state_ = kActive;
  dim_tried_ = false;
}

FrameInput Controller::Filter(const FrameInput &in) {
  const uint64_t now = in.timestamp_ms;
  if (!timer_started_) ResetTimer(now);

  const FrameInput swallowed(0, 0, false, 0, 0, now);
  const bool activity = in.keys_down != 0 || in.keys_held != 0 || in.touch_active;

  // Retry a failed restore from the main loop, never from the APT hook.
  const bool was_inactive = state_ != kActive;
  if (was_inactive && (activity || restoring_)) Restore();

  if (swallowing_) {
    if (activity) return swallowed;
    swallowing_ = false;
    ResetTimer(now);
    return swallowed;
  }

  if (activity) {
    if (was_inactive) {
      swallowing_ = true;
      ResetTimer(now);
      return swallowed;
    }
    ResetTimer(now);
    return in;
  }

  if (restoring_) return in;  // wait for the restore before idling again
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
