#pragma once

#include <vector>

#include <3ds.h>

#include "ft2build.h"
#include FT_FREETYPE_H

#include "ui/framebuffer_blit_utils.h"

class Text;

class TextRenderer {
public:
  TextRenderer(Text *parent);
  ~TextRenderer();

  void PrintChar(u32 ucs);
  void PrintChar(u32 ucs, u8 style);
  void PrintChar(u32 ucs, FT_Face face);
  void PrintString(const char *s);
  void PrintString(const char *s, u8 style);
  void PrintString(const char *s, FT_Face face);
  bool PrintNewLine();

  void ClearScreen();
  void ClearScreen(u16 *screen, u8 r, u8 g, u8 b);
  void ClearRect(u16 xl, u16 yl, u16 xh, u16 yh);
  void FillRect(u16 xl, u16 yl, u16 xh, u16 yh, u16 color);
  void DrawRect(u16 xl, u16 yl, u16 xh, u16 yh, u16 color);
  void CopyScreen(u16 *src, u16 *dst);

  u16 GetFgColor();
  u16 GetBgColor();
  void SetColorMode(int mode);
  int GetColorMode();
  void SetTextColorOverride(u16 color);
  void ClearTextColorOverride();

  void SetOrientation(u8 orientation);
  u8 GetOrientation() const;

  void GetPen(u16 *x, u16 *y);
  void GetPen(u16 &x, u16 &y);
  void SetPen(u16 x, u16 y);
  u16 GetPenX();
  u16 GetPenY();
  void InitPen();

  u16 *GetScreen();
  void SetScreen(u16 *s);

  void MarkScreenDirty(u16 *target);
  void MarkScreenDirtyRect(u16 *target, int x0, int y0, int x1, int y1);
  void MarkCurrentScreenDirty();
  void MarkCurrentScreenDirtyRect(int x0, int y0, int x1, int y1);
  void MarkAllScreensDirty();
  bool HasDirtyScreens() const;

  bool BlitToFramebuffer();
  bool PreconvertScreen(bool is_left, const u16 *src, std::vector<u8> &out,
                        framebuffer_blit_utils::PreconvertedKey *key);
  bool InstallPreconvertedScreen(bool is_left, std::vector<u8> &converted,
                                 const framebuffer_blit_utils::PreconvertedKey &key);

  void PrintSplash(u16 *screen);

  int GetDisplayWidth() const;
  int GetDisplayHeight() const;

  int GetStyle() const;
  void SetStyle(int s);
  int GetPixelSize() const;
  void SetPixelSizeVal(u8 s);
  bool GetFtc() const;
  u32 GetCodeprev() const;
  void SetCodeprev(u32 c);
  bool IsHit() const;
  void SetHit(bool h);
  bool IsLinebegan() const;
  void SetLinebegan(bool b);
  bool IsBold() const;
  void SetBold(bool b);
  bool IsItalic() const;
  void SetItalic(bool b);
  bool IsJustify() const;
  int GetLinespacing() const;
  bool IsAutoWrapEnabled() const;
  void SetAutoWrapEnabled(bool enabled);
  bool IsClipToContentEnabled() const;
  void SetClipToContentEnabled(bool enabled);
  void SetScriptScale(float s);
  float GetScriptScale() const;

private:
  Text *parent;

  u8 orientation_;
  int style;
  FT_Vector pen;
  u32 codeprev;
  bool hit;
  bool justify;
  int colorMode;

  bool splash_light_attempted;
  bool splash_light_loaded;
  u16 *splash_light_pixels;
  bool splash_dark_attempted;
  bool splash_dark_loaded;
  u16 *splash_dark_pixels;

  int stats_hits;
  int stats_misses;
  bool auto_wrap_enabled;
  bool clip_to_content_enabled;
  float script_scale_;

  bool EnsureSplashLoaded(bool dark);
  void DrawFallbackSplash();
};
