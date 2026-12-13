/*
    3dslibris - screen_idle_lcd.cpp
    gsp::Lcd glue for the screen idle controller. ARM-only; host tests
    exercise the state machine through fake LcdOps instead.
*/

#include "app/screen_idle_controller.h"

#include <3ds.h>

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

} // namespace

LcdOps MakeGspLcdOps() {
  LcdOps ops;
  ops.get_brightness = GspGetBrightness;
  ops.set_brightness = GspSetBrightness;
  ops.set_backlight = GspSetBacklight;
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
