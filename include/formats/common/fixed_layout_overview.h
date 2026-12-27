#pragma once

#include "formats/common/fixed_layout_preview_panel.h"
#include "formats/common/pdf_view_utils.h"

#include <algorithm>

namespace fixed_layout_viewport_utils {

// The frame marking the visible part of the page in the overview.
inline fixed_layout_preview_panel::Rect OverviewMarker(
    const pdf_view_utils::PreviewLayout &overview,
    const pdf_view_utils::NormalizedRect &viewport) {
  const fixed_layout_preview_panel::Rect marker = {
      overview.x +
          (int)(std::max(0.0f, viewport.left) * overview.width + 0.5f),
      overview.y +
          (int)(std::max(0.0f, viewport.top) * overview.height + 0.5f),
      std::max(1, (int)(std::min(1.0f, viewport.width) * overview.width +
                        0.5f)),
      std::max(1, (int)(std::min(1.0f, viewport.height) * overview.height +
                        0.5f))};
  return marker;
}

} // namespace fixed_layout_viewport_utils
