#pragma once

// View rules shared by PDF/XPS, comics and the image viewer.
#include "formats/common/fixed_layout_screen_constants.h"
#include "formats/common/pdf_view_utils.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace fixed_layout_viewport_utils {

enum PageTurnDirection {
  PAGE_TURN_LEFT_TO_RIGHT = 0,
  PAGE_TURN_RIGHT_TO_LEFT = 1,
};

struct ViewportCenter {
  float x;
  float y;
};

inline ViewportCenter DefaultPageTurnViewportCenter(
    PageTurnDirection direction = PAGE_TURN_LEFT_TO_RIGHT) {
  ViewportCenter center = {0.0f, 0.0f};
  if (direction == PAGE_TURN_RIGHT_TO_LEFT)
    center.x = 1.0f;
  return center;
}

// Page of the next (delta > 0) or previous chapter start, or -1.
template <typename Chapters>
int FindChapterPage(const Chapters &chapters, int current, int delta) {
  if (delta > 0) {
    for (size_t i = 0; i < chapters.size(); i++)
      if ((int)chapters[i].page > current)
        return (int)chapters[i].page;
  } else if (delta < 0) {
    for (size_t i = chapters.size(); i > 0; i--)
      if ((int)chapters[i - 1].page < current)
        return (int)chapters[i - 1].page;
  }
  return -1;
}

struct ViewportState {
  int zoom_index;
  int max_zoom_index;
  float center_x;
  float center_y;
  bool interaction_active;

  ViewportState()
      : zoom_index(2), max_zoom_index(3),
        center_x(0.5f), center_y(0.5f),
        interaction_active(false) {}
};

inline float ClampCenter(float v) {
  return (v < 0.0f) ? 0.0f : (v > 1.0f) ? 1.0f : v;
}

inline int ClampZoomIndex(int zoom_index, int max_zoom) {
  return std::max(0, std::min(zoom_index, max_zoom));
}

// True when the centre moved; differences too small to see are ignored.
inline bool SetViewportCenter(ViewportState *state, float x, float y) {
  if (!state) return false;
  if (std::abs(x - state->center_x) < 0.0005f &&
      std::abs(y - state->center_y) < 0.0005f)
    return false;
  state->center_x = x;
  state->center_y = y;
  return true;
}

inline bool PanViewport(ViewportState *state, float dx, float dy) {
  if (!state) return false;
  return SetViewportCenter(state, ClampCenter(state->center_x + dx),
                           ClampCenter(state->center_y + dy));
}

// One zoom step. Books never go below page fit nor above the device limit.
inline bool StepZoom(ViewportState *state, int delta, bool is_new_3ds) {
  if (!state || delta == 0) return false;
  const int next = std::min(
      state->max_zoom_index,
      pdf_view_utils::ClampInteractiveZoomIndexForDevice(
          state->zoom_index + delta, is_new_3ds));
  if (next == state->zoom_index) return false;
  state->zoom_index = next;
  return true;
}

// Centres the view on the point touched in the overview.
inline bool MoveViewportToPreview(ViewportState *state,
                                  const pdf_view_utils::PreviewLayout &preview,
                                  const pdf_view_utils::NormalizedRect &viewport,
                                  int touch_x, int touch_y) {
  const pdf_view_utils::NormalizedPoint center =
      pdf_view_utils::RecenterViewportFromPreview(preview, viewport, touch_x,
                                                  touch_y);
  return SetViewportCenter(state, center.x, center.y);
}

// Keeps the centre on what is really shown, so panning starts from there.
inline void SyncViewportCenter(ViewportState *state,
                               const pdf_view_utils::NormalizedRect &shown) {
  state->center_x = shown.left + shown.width * 0.5f;
  state->center_y = shown.top + shown.height * 0.5f;
}

// True when the reading orientation changed the size of a screen.
inline bool SyncTargetDims(unsigned char orientation, int *top_width,
                           int *top_height, int *bottom_width,
                           int *bottom_height) {
  const fixed_layout_screen::TargetDimensions top =
      fixed_layout_screen::TargetDims(orientation, true);
  const fixed_layout_screen::TargetDimensions bottom =
      fixed_layout_screen::TargetDims(orientation, false);
  if (*top_width == top.width && *top_height == top.height &&
      *bottom_width == bottom.width && *bottom_height == bottom.height)
    return false;
  *top_width = top.width;
  *top_height = top.height;
  *bottom_width = bottom.width;
  *bottom_height = bottom.height;
  return true;
}

inline int ClampPageIndex(int page_index, int page_count) {
  return std::max(0, std::min(page_index, page_count - 1));
}

inline void ResetViewport(ViewportState *state,
                          PageTurnDirection direction = PAGE_TURN_LEFT_TO_RIGHT) {
  if (!state) return;
  const ViewportCenter center = DefaultPageTurnViewportCenter(direction);
  state->center_x = center.x;
  state->center_y = center.y;
  state->interaction_active = false;
}

inline void ResetViewportForTargetChange(ViewportState *state,
                                         int fit_zoom_index) {
  if (!state)
    return;
  state->zoom_index = ClampZoomIndex(fit_zoom_index, state->max_zoom_index);
  state->center_x = 0.5f;
  state->center_y = 0.5f;
  state->interaction_active = false;
}

} // namespace fixed_layout_viewport_utils
