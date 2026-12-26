#pragma once

#include "ui/text.h"

// Text is shared by every view. A view that changes its size, style, margins
// or screen declares one of these first, and the reader's settings come back
// when it goes out of scope, whichever way the function returns.
class ScopedTextState {
public:
  enum ScreenOnExit {
    RestoreScreen,
    // Full-screen views that leave the screen they drew last selected.
    LeaveScreen
  };

  explicit ScopedTextState(Text *text, ScreenOnExit exit = RestoreScreen)
      : ts_(text) {
    if (!ts_)
      return;
    style_ = ts_->GetStyle();
    pixel_size_ = ts_->GetPixelSize();
    color_mode_ = ts_->GetColorMode();
    screen_ = exit == RestoreScreen ? ts_->GetScreen() : nullptr;
    margin_left_ = ts_->margin.left;
    margin_right_ = ts_->margin.right;
    margin_bottom_ = ts_->margin.bottom;
    auto_wrap_ = ts_->IsAutoWrapEnabled();
    clip_ = ts_->IsClipToContentEnabled();
  }

  ~ScopedTextState() {
    if (!ts_)
      return;
    ts_->SetStyle(style_);
    ts_->SetPixelSize((unsigned char)pixel_size_);
    ts_->SetColorMode(color_mode_);
    if (screen_)
      ts_->SetScreen(screen_);
    ts_->margin.left = margin_left_;
    ts_->margin.right = margin_right_;
    ts_->margin.bottom = margin_bottom_;
    ts_->SetAutoWrapEnabled(auto_wrap_);
    ts_->SetClipToContentEnabled(clip_);
  }

private:
  Text *ts_;
  int style_ = 0, pixel_size_ = 0, color_mode_ = 0;
  unsigned short *screen_ = nullptr;
  int margin_left_ = 0, margin_right_ = 0, margin_bottom_ = 0;
  bool auto_wrap_ = false, clip_ = false;

  ScopedTextState(const ScopedTextState &);
  ScopedTextState &operator=(const ScopedTextState &);
};
