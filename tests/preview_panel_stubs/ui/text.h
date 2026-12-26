#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

typedef uint16_t u16;

// Pixel-backed Text substitute for the preview panel's real drawing boundary.
class Text {
public:
  int width, height, stride, color_mode, orientation;
  u16 *screentop, *screenbottom, *screen;
  bool screenbottom_dirty, screentop_dirty;
  uint64_t screenbottom_cache_generation;
  unsigned writes;
  int dirty_x0 = 0, dirty_y0 = 0, dirty_x1 = 0, dirty_y1 = 0;
  std::vector<u16> bottom;

  Text(int w, int h, int o = 0)
      : width(w), height(h), stride(w + 3), color_mode(0), orientation(o),
        screentop(NULL), screenbottom(NULL), screen(NULL),
        screenbottom_dirty(false), screentop_dirty(false),
        screenbottom_cache_generation(0), writes(0),
        bottom((size_t)(w + 3) * h, 0xeeee) {
    screenbottom = bottom.data();
    screen = screenbottom;
  }
  int LogicalWidthFor(bool) const { return width; }
  int LogicalHeightFor(bool) const { return height; }
  int BufferStride() const { return stride; }
  int GetColorMode() const { return color_mode; }
  unsigned char GetOrientation() const { return orientation; }
  void SetScreen(u16 *value) { screen = value; }
  void MarkScreenDirty(u16 *target) { MarkScreenDirtyRect(target, 0, 0, width, height); }
  void MarkScreenDirtyRect(u16 *, int x0, int y0, int x1, int y1) {
    if (screenbottom_dirty) {
      dirty_x0 = std::min(dirty_x0, x0); dirty_y0 = std::min(dirty_y0, y0);
      dirty_x1 = std::max(dirty_x1, x1); dirty_y1 = std::max(dirty_y1, y1);
    } else {
      dirty_x0 = x0; dirty_y0 = y0; dirty_x1 = x1; dirty_y1 = y1;
    }
    screenbottom_dirty = true;
    ++writes;
  }
  void FillRect(u16 x0, u16 y0, u16 x1, u16 y1, u16 color) {
    MarkScreenDirtyRect(screen, x0, y0, x1, y1);
    for (int y = y0; y < std::min(height, (int)y1); ++y)
      for (int x = x0; x < std::min(width, (int)x1); ++x)
        bottom[(size_t)y * stride + x] = color;
  }
  void DrawRect(u16 x0, u16 y0, u16 x1, u16 y1, u16 color) {
    MarkScreenDirtyRect(screen, x0, y0, x1, y1);
    for (int y = y0; y < std::min(height, (int)y1); ++y)
      for (int x = x0; x < std::min(width, (int)x1); ++x)
        if (x == x0 || x == x1 - 1 || y == y0 || y == y1 - 1)
          bottom[(size_t)y * stride + x] = color;
  }
  void ClearScreen() { FillRect(0, 0, width, height, 0xffff); }
  bool HasDirtyScreens() const { return screenbottom_dirty || screentop_dirty; }
  void Present() {
    if (screenbottom_dirty) ++screenbottom_cache_generation;
    screenbottom_dirty = false;
    screentop_dirty = false;
  }
};
