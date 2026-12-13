#include "app/screen_idle_controller.h"

namespace screen_idle {
// Host builds have no LCD service: the feature stays off.
Controller *Instance() { return nullptr; }
}
