#pragma once

#include <stdint.h>

#include "shared/app_flow_utils.h"

namespace reader_input_utils {

bool FixedLayoutSupportsShoulderPageTurn(format_t format);

uint32_t ReflowablePageRepeatKeys(uint32_t circle_dir, uint32_t dpad_dir,
                                  bool include_circle_pad);

} // namespace reader_input_utils
