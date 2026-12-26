#pragma once

#include <stdint.h>

#include "shared/text_token_constants.h"

// Helpers for code that walks a page's token stream without drawing it.
namespace text_token_utils {

// Words that follow a token and belong to it. They must be skipped with it,
// never read as text.
inline unsigned PayloadWords(uint32_t token) {
  switch (token) {
  case TEXT_HR_BOUNDS:
    return 2;
  case TEXT_IMAGE:
  case TEXT_IMAGE_ALIGN:
  case TEXT_IMAGE_AUTHOR_WIDTH:
  case TEXT_LINE_START_X:
  case TEXT_FONT_SIZE:
  case TEXT_RTL_LINE_PX:
  case TEXT_LINK_START:
  case TEXT_UNDERLINE_STYLE:
  case TEXT_COLOR:
  case TEXT_BG_COLOR:
    return 1;
  default:
    return 0;
  }
}

// Index of the token after the one at `i`, skipping its payload. Never past
// `length`, even when a damaged page ends in the middle of a payload.
template <typename Index>
inline Index NextToken(const uint32_t *buf, Index length, Index i) {
  const Index left = length - i;
  const Index step = (Index)(1 + PayloadWords(buf[i]));
  return i + (step < left ? step : left);
}

// Style and layout tokens sit past the last Unicode codepoint.
inline bool IsLayoutToken(uint32_t token) { return token >= 0x110000; }

} // namespace text_token_utils
