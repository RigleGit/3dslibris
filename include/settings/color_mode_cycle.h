#pragma once

#include "settings/prefs_action_utils.h"

namespace settings {

// The one way to move to the next colour mode. The write is only requested:
// the main loop does it later, on an idle frame.
template <typename AppT> inline void CycleColorMode(AppT &app) {
  if (!app.ts)
    return;
  app.SetColorMode(NextCyclicSetting(app.ts->GetColorMode(), 6));
  if (app.prefs)
    app.prefs->RequestWrite();
}

} // namespace settings
