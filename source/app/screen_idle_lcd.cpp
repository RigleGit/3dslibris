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
bool g_lcd_ready = false;

bool GspGetBrightness(uint32_t screen, uint32_t *raw, void *) {
  u32 value = 0;
  if (!R_SUCCEEDED(GSPLCD_GetBrightness(screen, &value)))
    return false;
  *raw = value;
  return true;
}

bool GspSetBrightness(uint32_t screen, uint32_t raw, void *) {
  return R_SUCCEEDED(GSPLCD_SetBrightnessRaw(screen, raw));
}

bool GspSetBacklight(uint32_t screen, bool on, void *) {
  return R_SUCCEEDED(on ? GSPLCD_PowerOnBacklight(screen)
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
  if (!R_SUCCEEDED(gspLcdInit()))
    return;
  g_lcd_ready = true;
  static Controller controller(MakeGspLcdOps());
  g_controller = &controller;
}

void ExitPlatform() {
  if (g_controller)
    g_controller->Restore();
  g_controller = nullptr;
  if (g_lcd_ready) {
    gspLcdExit();
    g_lcd_ready = false;
  }
}

Controller *Instance() { return g_controller; }

} // namespace screen_idle
