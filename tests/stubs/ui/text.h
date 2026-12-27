/*
 * Minimal Text stub for host integration tests.
 * Replaces ui/text.h when compiled with -I tests/stubs.
 * Returns fixed layout metrics so reflowable parsers can produce pages
 * without a real FreeType/framebuffer setup.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "3ds/types.h"
#include "shared/text_screen_geometry.h"
#include "shared/text_token_constants.h"
#include "ui/screen_constants.h"

class IStatusReporter;
typedef struct FT_FaceRec_ *FT_Face;

class Text {
public:
  int pixelsize;
  int color_mode = 0;
  u32 font_revision = 0;
  struct { u8 r, g, b; } bgcolor;
  u16 fgcolor;
  bool usefgcolor;
  bool usebgcolor;
  u16 *screen, *screentop, *screenbottom, *offscreen;
  struct { int left, right, top, bottom; } margin;
  struct { int width, height; } display;
  int linespacing;
  bool linebegan, bold, italic;
  u64 screenbottom_cache_generation = 1;
  bool screentop_dirty, screenbottom_dirty;

  // Opt-in recording for tests that exercise the real Page::Draw loop.
  bool capture_rendered_text = false;
  mutable unsigned advance_calls = 0;
  bool landscape = false;
  int pen_x = 0, pen_y = 0;
  std::string rendered_ascii;
  std::vector<std::string> printed_strings;
  int clipped_glyphs = 0;
  struct RenderedGlyph { u32 codepoint; int x, y; u16 *screen; u8 style; int width, height; bool colored; u16 color; };
  std::vector<RenderedGlyph> rendered_glyphs;
  struct RenderedRect { int x0, y0, x1, y1; u16 *screen; };
  std::vector<RenderedRect> rendered_rects;

  Text()
      : pixelsize(14), fgcolor(0), usefgcolor(false), usebgcolor(false),
        screen(nullptr), screentop(nullptr), screenbottom(nullptr),
        offscreen(nullptr), linespacing(1), linebegan(false), bold(false),
        italic(false), screentop_dirty(true), screenbottom_dirty(true) {
    bgcolor.r = 15; bgcolor.g = 15; bgcolor.b = 15;
    margin.left = MARGINLEFT; margin.right = MARGINRIGHT;
    margin.top = MARGINTOP; margin.bottom = MARGINBOTTOM;
    display.width = PAGE_WIDTH; display.height = PAGE_HEIGHT;
  }
  ~Text() {}

  // Layout metrics
  u8 GetHeight() const { return (u8)pixelsize; }
  u8 GetDescent() const { return (u8)(pixelsize / 4); }
  // U+00AD (soft hyphen) measures 0, as in the real Text.
  u8 GetAdvance(u32 c) const {
    ++advance_calls;
    return c == 0x00AD ? 0 : (u8)(pixelsize * 8 / 14);
  }
  u8 GetAdvance(u32 c, u8) const { return GetAdvance(c); }
  u16 GetBgColor() const { return ((bgcolor.r >> 3) << 11) | ((bgcolor.g >> 2) << 5) | (bgcolor.b >> 3); }
  u8 GetPixelSize() const { return (u8)pixelsize; }
  u32 GetFontRevision() const { return font_revision; }
  FT_Face GetFace(u8) { return nullptr; }
  bool PrewarmGlyph(u32, FT_Face) { return false; }
  void SetPixelSize(u8 size) { pixelsize = (int)size; }
  // 0 by default; tests that measure layout set a per-byte advance.
  int string_advance_per_byte = 0;
  int GetStringAdvance(const char *s) {
    int n = 0;
    for (int i = 0; s && s[i]; ++i) {
      if ((unsigned char)s[i] == 0xC2 && (unsigned char)s[i + 1] == 0xAD)
        ++i; // soft hyphen
      else
        ++n;
    }
    return n * string_advance_per_byte;
  }

  // Style
  void SetStyle(int) {}
  int GetStyle() const { return 0; }
  std::string font_files[9], fallback_files[8];
  std::string GetFontFile(u8 style) const { return style < 9 ? font_files[style] : ""; }
  std::string GetFallbackFontFile(int index) const { return index >= 0 && index < 8 ? fallback_files[index] : ""; }
  long font_file_size = 1000;
  long GetFontFileSize(const std::string &) const { return font_file_size; }
  void SetFontFile(const char *, u8) { ++font_revision; }
  std::string GetFontFile(u8, int) const { return ""; }
  int GetColorMode() { return color_mode; }
  void SetColorMode(int value) { color_mode = value; }
  // Theme ink unless a text colour override is active.
  u16 GetFgColor() {
    if (usefgcolor) return fgcolor;
    return (color_mode == 1 || color_mode == 4) ? 0xFFFF : 0x0000;
  }
  u16 GetBgColor() {
    return ((u16)(bgcolor.r >> 3) << 11) |
           ((u16)(bgcolor.g >> 2) << 5) | (u16)(bgcolor.b >> 3);
  }
  void SetTextColorOverride(u16 c) { fgcolor = c; usefgcolor = true; }
  void ClearTextColorOverride() { usefgcolor = false; }

  // Reporter
  void SetReporter(IStatusReporter *) {}
  IStatusReporter *GetReporter() const { return nullptr; }
  void SetFontDir(const std::string &) {}

  // Pen / position
  void InitPen() {
    if (capture_rendered_text) {
      pen_x = margin.left;
      pen_y = margin.top + GetHeight();
    }
  }
  u16 GetPenX() { return (u16)pen_x; }
  u16 GetPenY() { return (u16)pen_y; }
  void SetPen(u16 x, u16 y) {
    if (capture_rendered_text) { pen_x = x; pen_y = y; }
  }

  // Geometry, as the real Text: portrait is 240 wide, landscape 400 or 320.
  // Tests may narrow or widen the portrait column through display.width;
  // display.height is only the buffer stride.
  bool IsWideTopScreenActive() const { return false; }
  bool IsWideTopScreenCapable() { return false; }
  bool SetTopScreenWideMode(bool) { return true; }
  u16 *BeginWideTopBlit(int, int, int, int) { return nullptr; }
  u8 GetOrientation() const {
    return landscape ? orientation_utils::ORIENT_LANDSCAPE
                     : orientation_utils::ORIENT_TURNED_LEFT;
  }
  int BufferStride() const { return display.height; }
  text_screen_geometry::ScreenGeometry GeometryFor(bool is_left_buffer) const {
    return text_screen_geometry::ResolveTextScreenGeometry(GetOrientation(),
                                                           is_left_buffer);
  }
  int LogicalWidthFor(bool is_left_buffer) const {
    return landscape ? GeometryFor(is_left_buffer).width : display.width;
  }
  int LogicalHeightFor(bool is_left_buffer) const {
    return GeometryFor(is_left_buffer).height;
  }
  int LogicalWidth() const { return LogicalWidthFor(screen == screentop); }
  int LogicalHeight() const { return LogicalHeightFor(screen == screentop); }

  // Screen management
  u16 *GetScreen() { return screen; }
  void SetScreen(u16 *s) { screen = s; }
  void MarkScreenDirty(u16 *) {}
  void MarkScreenDirtyRect(u16 *, int, int, int, int) {}
  void CopyScreen(u16 *, u16 *) {}

  // Drawing
  struct FilledRect { int x0, y0, x1, y1; u16 color; };
  std::vector<FilledRect> filled_rects;
  void FillRect(u16 x0, u16 y0, u16 x1, u16 y1, u16 color) {
    if (capture_rendered_text) filled_rects.push_back({x0, y0, x1, y1, color});
  }
  void DrawRect(u16 x0, u16 y0, u16 x1, u16 y1, u16) {
    if (capture_rendered_text) rendered_rects.push_back({x0, y0, x1, y1, screen});
  }
  bool PrintNewLine() {
    if (!capture_rendered_text) return false;
    pen_x = margin.left;
    const int next_y = pen_y + GetHeight() + linespacing;
    if (next_y > LogicalHeight() - margin.bottom) return false;
    pen_y = next_y;
    return true;
  }
  void ClearScreen() {}
  void PrintChar(u32 c) { PrintChar(c, TEXT_STYLE_REGULAR); }
  void PrintChar(u32 c, u8 style) {
    if (!capture_rendered_text || c == 0x00AD) return; // never drawn
    if (c >= 32)
      rendered_glyphs.push_back({c, pen_x, pen_y, screen, style, GetAdvance(c), GetHeight(), usefgcolor, fgcolor});
    if (c > 32 && c < 127) {
      if (pen_y <= LogicalHeight() - margin.bottom &&
          pen_x + GetAdvance(c) <= LogicalWidth() - margin.right)
        rendered_ascii += (char)c;
      else
        clipped_glyphs++;
    }
    pen_x += GetAdvance(c);
  }
  void PrintString(const char *value) { if (value) printed_strings.push_back(value); }
  void PrintString(const char *value, u8) { PrintString(value); }

  // Wrap / clip flags
  bool IsAutoWrapEnabled() const { return false; }
  void SetAutoWrapEnabled(bool) {}
  bool IsClipToContentEnabled() const { return false; }
  void SetClipToContentEnabled(bool) {}

  // Script scale (superscript/subscript)
  void SetScriptScale(float) {}
  float GetScriptScale() const { return 1.0f; }
};
