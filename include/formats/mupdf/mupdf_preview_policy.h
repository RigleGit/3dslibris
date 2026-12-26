#pragma once

// What to do about the overview (bottom screen) when a page is drawn.
namespace mupdf_preview_policy {

enum Action {
  Ensure, // Make sure it exists now; without it the page cannot be shown.
  Defer,  // Draw the sharp page first and render the overview when idle.
  Skip    // It already failed; keep the sharp page and leave it blank.
};

inline Action Resolve(bool use_mosaic, bool preview_valid, bool preview_failed,
                      bool has_sharp_tiles) {
  if (!use_mosaic || preview_valid)
    return Ensure;
  if (!preview_failed)
    return Defer;
  return has_sharp_tiles ? Skip : Ensure;
}

} // namespace mupdf_preview_policy
