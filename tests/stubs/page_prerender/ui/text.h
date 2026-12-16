#pragma once
#include "shared/status_reporter.h"
#include "ui/framebuffer_blit_utils.h"
#include <3ds.h>
#include <vector>
class Text {
public:
  struct Color { u8 r = 0, g = 0, b = 0; };
  struct Margin { int left = 0, right = 0, top = 0, bottom = 0; };
  u16 *screenleft = nullptr, *screenright = nullptr, *screen = nullptr;
  bool screenleft_dirty = false, screenright_dirty = false;
  framebuffer_blit_utils::DirtyRect screenleft_dirty_rect, screenright_dirty_rect;
  bool linebegan = false, bold = false, italic = false;
  bool usefgcolor = false, usebgcolor = false;
  u16 fgcolor = 0;
  Color bgcolor;
  Margin margin;
  int linespacing = 0;
  bool wide_top = false;
  bool preconvert_ok = true;
  unsigned left_conversions = 0, right_conversions = 0;

  bool IsWideTopScreenActive() const { return wide_top; }
  unsigned GetFontRevision() const { return 1; }
  int GetPixelSize() const { return 12; }
  int GetColorMode() const { return 0; }
  IStatusReporter *GetReporter() const { return nullptr; }
  void GetPen(u16 &x, u16 &y) const { x = y = 0; }
  void SetPen(u16, u16) {}
  int BufferStride() const { return 400; }
  int LogicalWidthFor(bool) const { return 240; }
  int LogicalHeightFor(bool) const { return 320; }
  void MarkScreenDirty(u16 *) {}
  bool PreconvertScreen(bool left, const u16 *, std::vector<u8> &out,
                        framebuffer_blit_utils::PreconvertedKey *) {
    (left ? left_conversions : right_conversions)++;
    out.resize(240 * 400 * 3);
    return preconvert_ok;
  }
  bool InstallPreconvertedScreen(bool, std::vector<u8> &,
                                 const framebuffer_blit_utils::PreconvertedKey &) {
    return true;
  }
};
