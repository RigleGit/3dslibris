/*
    3dslibris - mobi_image_token.h

    Id bytes of the inline images inside the extracted MOBI text.

    An image travels through the cleanup passes and the pagination stream as
    [context] TEXT_IMAGE hi lo. The text around it is split at newlines and
    trimmed at blanks, so neither id byte may look like one of those: hi is
    0x40..0xBF (0xC0 and above belongs to mobi_link_token.h) and lo is always
    above 0x7F.
*/

#pragma once

#include <stdint.h>

namespace mobi_image_token {

static const unsigned char kHiBase = 0x40;
static const unsigned kMaxImageId = 0x3FFF; // 7 + 7 payload bits

// False when the id does not fit; such an image is left out of the text.
inline bool Encode(unsigned id, unsigned char *hi, unsigned char *lo) {
  if (id > kMaxImageId)
    return false;
  *hi = (unsigned char)(kHiBase + (id >> 7));
  *lo = (unsigned char)(0x80 | (id & 0x7F));
  return true;
}

inline uint16_t Decode(unsigned char hi, unsigned char lo) {
  return (uint16_t)((((unsigned)(hi - kHiBase) & 0x7F) << 7) |
                    ((unsigned)lo & 0x7F));
}

} // namespace mobi_image_token
