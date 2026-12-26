#pragma once
// Only the state a view can change.
struct Text {
  int style = 0, size = 12, color = 0;
  unsigned short pixels[2] = {0, 0}, *screen = pixels;
  struct { int left, right, top, bottom; } margin{12, 12, 10, 36};
  bool wrap = true, clip = false;
  int GetStyle() { return style; }
  void SetStyle(int v) { style = v; }
  unsigned char GetPixelSize() { return (unsigned char)size; }
  void SetPixelSize(unsigned char v) { size = v; }
  int GetColorMode() { return color; }
  void SetColorMode(int v) { color = v; }
  unsigned short *GetScreen() { return screen; }
  void SetScreen(unsigned short *v) { screen = v; }
  bool IsAutoWrapEnabled() const { return wrap; }
  void SetAutoWrapEnabled(bool v) { wrap = v; }
  bool IsClipToContentEnabled() const { return clip; }
  void SetClipToContentEnabled(bool v) { clip = v; }
};
