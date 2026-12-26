
// Added to the 3ds.h stand-in when the real text renderer is built on the
// host: framebuffers exist but nothing is shown.
#ifndef LAYOUT_PLATFORM_H
#define LAYOUT_PLATFORM_H
enum { CFG_MODEL_2DS = 3, GFX_TOP = 0, GFX_BOTTOM = 1, GFX_LEFT = 0 };
inline bool R_FAILED(int result) { return result < 0; }
inline int cfguInit() { return -1; }
inline int CFGU_GetSystemModel(u8 *) { return -1; }
inline void cfguExit() {}
inline void gfxSetWide(bool) {}
inline u8 *gfxGetFramebuffer(int, int, u16 *, u16 *) { return nullptr; }
#endif
