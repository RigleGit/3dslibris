/*
    3dslibris - text.h
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Summary:
    - Central text renderer/typesetter backed by FreeType.
    - Manages dual software framebuffers and screen dirty-state tracking.
    - Exposes glyph caching, UTF-8 decoding, and UI/splash text primitives.
*/

#pragma once

#include <cstddef>
#include <3ds.h>
#include <string>
#include <vector>

#include "shared/text_screen_geometry.h"
#include "ui/framebuffer_blit_utils.h"
#include "ui/font_manager.h"
#include "ui/text_tokens.h"
#include "ui/text_renderer.h"
#include "shared/status_reporter.h"

//! Reference: FreeType2 online documentation
#define EMTOPIXEL (float)(POINTSIZE * DPI / 72.0)

//! Reference: http://www.displaymate.com/psp_ds_shootout.htm
#define DPI 110

#define CACHESIZE 512

//! Typesetter singleton that provides all text rendering services.

//! Implemented atop FreeType 2.
//! Attempts to cache for draw performance using a homemade cache.
//! The code using FreeType's cache is inoperative.

class Text {

public:
  int pixelsize;
  struct {
    u8 r;
    u8 g;
    u8 b;
  } bgcolor;
  u16 fgcolor;
  bool usefgcolor;
  bool usebgcolor;
  //! Pointers to screens and which one is current.
  u16 *screen, *screenleft, *screenright;
  //! Offscreen buffer. Only used when OFFSCREEN defined.
  u16 *offscreen;
  std::vector<u8> screenleft_fb_cache;
  std::vector<u8> screenright_fb_cache;
  u64 screenleft_cache_generation;
  u64 screenright_cache_generation;
  framebuffer_blit_utils::PhysicalFramebufferSyncState screenleft_hw_sync;
  framebuffer_blit_utils::PhysicalFramebufferSyncState screenright_hw_sync;
  framebuffer_blit_utils::DirtyRect screenleft_dirty_rect;
  framebuffer_blit_utils::DirtyRect screenright_dirty_rect;
  struct {
    int left, right, top, bottom;
  } margin;
  struct {
    int width, height;
  } display;
  int linespacing;
  bool linebegan, bold, italic;
  bool screenleft_dirty, screenright_dirty;
  //! True while a screen's cache holds the full conversion of its surface
  //! installed by InstallPreconvertedScreen; cleared by the blit.
  bool screenleft_preconverted, screenright_preconverted;

  Text();
  ~Text();
  Text(const Text &) = delete;
  Text &operator=(const Text &) = delete;

  //! Row stride of the square software buffers; orientation-independent.
  int BufferStride() const { return text_screen_geometry::kBufferStridePx; }
  text_screen_geometry::ScreenGeometry GeometryFor(bool is_left_buffer) const;
  int LogicalWidthFor(bool is_left_buffer) const;
  int LogicalHeightFor(bool is_left_buffer) const;
  //! Logical dimensions of the current target screen.
  int LogicalWidth() const;
  int LogicalHeight() const;

  bool IsWideTopScreenCapable();
  bool SetTopScreenWideMode(bool wide);
  bool IsWideTopScreenActive() const { return wide_top_pixels_ != nullptr; }
  // Fixed-layout blits keep logical coordinates; only this packed surface has
  // twice the sample density along the panel's horizontal axis.
  u16 *BeginWideTopBlit(int x, int y, int width, int height);
  // Transition-only snapshot of a GPU-produced physical framebuffer.
  void RestoreGpuTop(const u8 *framebuffer, int physical_height, u8 orientation);

  void SetReporter(IStatusReporter *reporter);
  IStatusReporter *GetReporter() const;
  void SetFontDir(const std::string &dir);
  int Init();
  void InitPen(void);

  inline u8 GetAdvance(u32 ucs) { return GetAdvance(ucs, GetFace(GetStyle())); };
  inline u8 GetAdvance(u32 ucs, u8 astyle) { return GetAdvance(ucs, GetFace(astyle)); };
  u8 GetCharCode(const char *txt, u32 *code);
  u8 GetCharCode(const char *txt, size_t remaining, u32 *code);
  u8 GetCharCountInsideWidth(const char *txt, u8 style, u8 pixels);
  FT_Face GetFace();
  FT_Face GetFace(u8 astyle);
  std::string GetFontFile(u8 style);
  // Size of a font file named as in the settings, or -1.
  long GetFontFileSize(const std::string &name) const;
  std::string GetFallbackFontFile(int index) const;
  std::string GetFontName(u8 style);
  bool GetFontName(std::string &s);
  u8 GetHeight(void);
  u8 GetAscent(void);
  u8 GetDescent(void);
  bool GetInvert();
  void GetPen(u16 *x, u16 *y);
  void GetPen(u16 &x, u16 &y);
  u16 GetPenX();
  u16 GetPenY();
  u8 GetPixelSize();
  u32 GetFontRevision() const;
  u16 *GetScreen();
  int GetStringAdvance(const char *txt);
  u8 GetStringWidth(const char *txt, u8 style);
  int GetStyle();

  void SetColorMode(int mode);
  int GetColorMode();
  bool IsAutoWrapEnabled() const;
  void SetAutoWrapEnabled(bool enabled);
  bool IsClipToContentEnabled() const;
  void SetClipToContentEnabled(bool enabled);
  void SetScriptScale(float s);
  float GetScriptScale() const;
  void SetOrientation(u8 orientation);
  u8 GetOrientation() const;
  void SetPen(u16 x, u16 y);
  void SetPixelSize(u8 size);
  void SetTextColorOverride(u16 color);
  void ClearTextColorOverride();
  void SetFace(u8 astyle);
  void SetFontFile(const char *path, u8 style);
  bool SetFallbackFontFile(int index, const char *path);
  void ClearFallbackFonts();
  void AutoLoadFallbackFonts();
  void SetScreen(u16 *s);
  void SetStyle(int astyle);
  void MarkScreenDirty(u16 *target);
  void MarkScreenDirtyRect(u16 *target, int x0, int y0, int x1, int y1);
  void MarkCurrentScreenDirty();
  void MarkCurrentScreenDirtyRect(int x0, int y0, int x1, int y1);
  void MarkAllScreensDirty();
  bool HasDirtyScreens() const;

  void ClearCache();
  void ClearCache(u8 style);
  void ClearRect(u16 xl, u16 yl, u16 xh, u16 yh);
  void FillRect(u16 xl, u16 yl, u16 xh, u16 yh, u16 color);
  void DrawRect(u16 xl, u16 yl, u16 xh, u16 yh, u16 color);

  u16 GetFgColor();
  u16 GetBgColor();
  void ClearScreen();
  void ClearScreen(u16 *, u8, u8, u8);
  void CopyScreen(u16 *src, u16 *dst);
  bool BlitToFramebuffer();
  // Idle pre-conversion of a logical surface to the physical layout, exactly
  // as a full-rect blit would convert it. False when this screen's layout
  // (wide top, no framebuffer) is not eligible.
  bool PreconvertScreen(bool is_left, const u16 *src, std::vector<u8> &out,
                        framebuffer_blit_utils::PreconvertedKey *key);
  // Swaps `converted` in as the screen's cache after its surface was replaced
  // by the pixels it was converted from. `converted` then holds the old cache.
  bool InstallPreconvertedScreen(bool is_left, std::vector<u8> &converted,
                                 const framebuffer_blit_utils::PreconvertedKey &key);

  void PrintChar(u32 ucs);
  void PrintChar(u32 ucs, u8 style);
  bool PrintNewLine(void);
  void PrintString(const char *string);
  void PrintString(const char *string, u8 style);
  void PrintSplash(u16 *screen);

  // Loads a glyph into the glyph cache exactly as drawing would (same face
  // and fallback resolution). Returns true if it was a cache miss (new entry).
  bool PrewarmGlyph(u32 ucs, FT_Face face);

private:
  friend class FontManager;
  friend class TextRenderer;
  friend class FontMenu;
  IStatusReporter *reporter_;
  u16 *wide_top_pixels_;
  u8 *wide_top_fb_cache_;
  framebuffer_blit_utils::DirtyRect wide_top_ui_dirty_;
  bool wide_top_valid_;
  int wide_top_capable_;
  FontManager *fm;
  TextRenderer *tr;

  void SyncWideTopUiRect();

  inline int CacheGlyph(u32 ucs) { return CacheGlyph(ucs, (u8)GetStyle()); }
  inline int CacheGlyph(u32 ucs, u8 style) {
    return CacheGlyph(ucs, GetFace(style));
  }
  int CacheGlyph(u32 ucs, FT_Face face);
  void ClearCache(FT_Face face);
  inline FT_GlyphSlot GetGlyph(u32 ucs, int flags) {
    return GetGlyph(ucs, flags, GetFace((u8)GetStyle()));
  };
  inline FT_GlyphSlot GetGlyph(u32 ucs, int flags, u8 astyle) {
    return GetGlyph(ucs, flags, GetFace(astyle));
  };
  FT_GlyphSlot GetGlyph(u32 ucs, int flags, FT_Face face);
  FT_Error GetGlyphBitmap(u32 ucs, FTC_SBit *asbit, FTC_Node *anode = NULL);
  FT_UInt GetGlyphIndex(u32 ucs);
  u8 GetAdvance(u32 ucs, FT_Face face);
  u8 GetStringWidth(const char *txt, FT_Face face);

  void PrintChar(u32 ucs, FT_Face face);
  void PrintString(const char *string, FT_Face face);
  void ReportFace(FT_Face face);
};

// Logical height of the given screen buffer for the active orientation
// (portrait: 400 top / 320 bottom; landscape: 240 both).
inline int ScreenHeightPx(const u16 *screen, const Text *ts) {
  return ts->LogicalHeightFor(screen == ts->screenleft);
}
