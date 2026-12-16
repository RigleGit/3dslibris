/*
    3dslibris - screen_idle_lcd.cpp
    gsp::Lcd glue for the screen idle controller. ARM-only; host tests
    exercise the state machine through fake LcdOps instead.
*/

#include "app/screen_idle_controller.h"

#include <3ds.h>
#include <string.h>

namespace screen_idle {

static_assert(kScreenTop == GSPLCD_SCREEN_TOP, "screen id mismatch");
static_assert(kScreenBottom == GSPLCD_SCREEN_BOTTOM, "screen id mismatch");

namespace {

Controller *g_controller = nullptr;

// Each call opens and closes its own gsp::Lcd session. Holding one for the
// app's lifetime left the HOME Menu unable to take over (HOME hung the app).
struct LcdSession {
  bool ok;
  LcdSession() : ok(R_SUCCEEDED(gspLcdInit())) {}
  ~LcdSession() {
    if (ok)
      gspLcdExit();
  }
};

bool GspGetBrightness(uint32_t screen, uint32_t *raw, void *) {
  LcdSession session;
  if (!session.ok)
    return false;
  u32 value = 0;
  if (!R_SUCCEEDED(GSPLCD_GetBrightness(screen, &value)))
    return false;
  *raw = value;
  return true;
}

bool GspSetBrightness(uint32_t screen, uint32_t raw, void *) {
  LcdSession session;
  return session.ok && R_SUCCEEDED(GSPLCD_SetBrightnessRaw(screen, raw));
}

bool GspSetBacklight(uint32_t screen, bool on, void *) {
  LcdSession session;
  return session.ok && R_SUCCEEDED(on ? GSPLCD_PowerOnBacklight(screen)
                                      : GSPLCD_PowerOffBacklight(screen));
}

// Color lookup table of each LCD: every channel of every pixel goes through it
// on its way to the panel, so darkening it dims whatever is on screen without
// redrawing. Luma's screen filters live in the same table, so the original is
// read first and put back as it was.
const int kLutEntries = 256;
u32 g_saved_lut[2][kLutEntries];

int LutSlot(uint32_t screen) { return screen == kScreenTop ? 0 : 1; }
u32 LutIndexReg(int slot) { return slot == 0 ? 0x400480 : 0x400580; }

bool ReadLut(int slot, u32 *out) {
  const u32 index_reg = LutIndexReg(slot);
  for (u32 i = 0; i < (u32)kLutEntries; i++) {
    // The index is set every time: Luma may move it between two calls.
    if (R_FAILED(GSPGPU_WriteHWRegs(index_reg, &i, 4)) ||
        R_FAILED(GSPGPU_ReadHWRegs(index_reg + 4, &out[i], 4)))
      return false;
    out[i] &= 0xFFFFFF;
  }
  return true;
}

// Index and entry are neighbours, so one call writes both.
bool WriteLut(int slot, const u32 *lut, int shift) {
  const u32 mask = (0xFFu >> shift) * 0x010101u;
  bool ok = true;
  for (u32 i = 0; i < (u32)kLutEntries; i++) {
    const u32 pair[2] = {i, (lut[i] >> shift) & mask};
    ok = R_SUCCEEDED(GSPGPU_WriteHWRegs(LutIndexReg(slot), pair, 8)) && ok;
  }
  return ok;
}

bool GspSetFilter(uint32_t screen, bool on, void *) {
  static u32 check[kLutEntries];
  const int slot = LutSlot(screen);
  u32 *const saved = g_saved_lut[slot];
  if (!on)
    return WriteLut(slot, saved, 0) && ReadLut(slot, check) &&
           memcmp(saved, check, sizeof(check)) == 0;
  // Only touch a table that can be put back: two equal reads that are not
  // blank (registers that cannot be read, as in an emulator).
  if (!ReadLut(slot, saved) || !ReadLut(slot, check) ||
      memcmp(saved, check, sizeof(check)) != 0)
    return false;
  bool blank = true;
  for (int i = 1; i < kLutEntries && blank; i++)
    blank = saved[i] == saved[0];
  if (blank)
    return false;
  WriteLut(slot, saved, 1); // a partial write still has to be undone
  return true;
}

} // namespace

LcdOps MakeGspLcdOps() {
  LcdOps ops;
  ops.get_brightness = GspGetBrightness;
  ops.set_brightness = GspSetBrightness;
  ops.set_backlight = GspSetBacklight;
  ops.set_filter = GspSetFilter;
  ops.ctx = nullptr;
  return ops;
}

void InitPlatform() {
  if (g_controller)
    return;
  // Probe once that the service is reachable; do not keep the session.
  if (!R_SUCCEEDED(gspLcdInit()))
    return;
  gspLcdExit();
  static Controller controller(MakeGspLcdOps());
  g_controller = &controller;
}

void ExitPlatform() {
  if (g_controller)
    g_controller->Restore();
  g_controller = nullptr;
}

Controller *Instance() { return g_controller; }

} // namespace screen_idle
