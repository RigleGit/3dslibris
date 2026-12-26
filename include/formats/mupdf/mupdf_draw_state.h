#pragma once

// What a PDF view still owes the reader, and what it must not try again.
// Drawing shows the best picture at hand; the idle pump finishes the rest once
// the reader stops pressing buttons.
class MuPdfDrawState {
public:
  // Sharp render of the visible area.
  //
  // After a zoom change the old picture may still cover the view. It is shown
  // scaled, and the sharp render waits until input is idle. The pump only
  // releases it: the next draw owns the GPU context and does the work.
  void ZoomChanged(bool old_picture_covers_view) {
    sharp_ = old_picture_covers_view ? kWaitsForIdle : kNothing;
  }
  bool SharpWaitsForIdle() const { return sharp_ == kWaitsForIdle; }
  bool ReleaseSharp() {
    if (sharp_ != kWaitsForIdle)
      return false;
    sharp_ = kReleased;
    return true;
  }
  void SharpDone() { sharp_ = kNothing; }

  // Overview of the page (bottom screen).
  void SetOverviewPending(bool pending) { overview_pending_ = pending; }
  bool OverviewPending() const { return overview_pending_; }
  // It failed when idle: do not put it off again for this page.
  void OverviewFailed(int page) { overview_failed_page_ = page; }
  bool HasOverviewFailed(int page) const {
    return overview_failed_page_ == page;
  }

  // Once the GPU refuses a picture, the CPU draws it until a new picture is
  // rendered. Otherwise every pan would try and fail again.
  void GpuFailed() { gpu_failed_ = true; }
  void AllowGpu() { gpu_failed_ = false; }
  bool HasGpuFailed() const { return gpu_failed_; }

private:
  enum Sharp { kNothing, kWaitsForIdle, kReleased };
  Sharp sharp_ = kNothing;
  bool overview_pending_ = false;
  int overview_failed_page_ = -1;
  bool gpu_failed_ = false;
};
