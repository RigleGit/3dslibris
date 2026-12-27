#include "reader/fixed_layout_input_utils.h"

namespace reader_input_utils {

bool FixedLayoutSupportsShoulderPageTurn(format_t format) {
  return format == FORMAT_PDF || format == FORMAT_CBZ;
}

uint32_t ReflowablePageRepeatKeys(uint32_t circle_dir, uint32_t dpad_dir,
                                  bool include_circle_pad) {
  return include_circle_pad ? (circle_dir | dpad_dir) : dpad_dir;
}

} // namespace reader_input_utils
