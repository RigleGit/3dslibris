#pragma once

#include "settings/prefs_action_utils.h"
#include "ui/ui_button_skin.h"

namespace settings {

// The one way to move to the next colour mode. The write is only requested:
// the main loop does it later, on an idle frame.
template <typename TextT, typename ModeT, typename PrefsT>
inline void CycleColorMode(TextT *ts, ModeT *app_color_mode, PrefsT *prefs) {
  if (!ts)
    return;
  const int next = NextCyclicSetting(ts->GetColorMode(), 6);
  ts->SetColorMode(next);
  UiButtonSkin_SetColorMode(next);
  *app_color_mode = static_cast<ModeT>(next);
  ts->MarkAllScreensDirty();
  if (prefs)
    prefs->RequestWrite();
}

} // namespace settings
