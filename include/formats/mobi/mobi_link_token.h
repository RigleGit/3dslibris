/*
    3dslibris - mobi_link_token.h

    Inline link markers of the extracted MOBI text.

    A link boundary travels through the cleanup passes and the pagination
    stream as a three byte token in the grammar of an inline image
    (TEXT_IMAGE, hi, lo), so every pass that already protects image tokens
    protects links too. A link id occupies the image id range an image can
    never reach (hi >= 0xC0, i.e. image 49152 and above) and keeps both bytes
    above 0x7F, so no byte of it is a newline, carriage return or space.
    Id 0 closes the open link; ids 1..kMaxLinkId open one.
*/

#pragma once

#include <stdint.h>

namespace mobi_link_token {

static const unsigned char kImageLead = 6; // TEXT_IMAGE
static const unsigned char kHiBase = 0xC0;
static const unsigned kMaxLinkId = 0x1FFF; // 6 + 7 payload bits

inline bool IsLinkHi(unsigned char hi) { return hi >= kHiBase; }

inline void Encode(unsigned id, unsigned char *hi, unsigned char *lo) {
  *hi = (unsigned char)(kHiBase | ((id >> 7) & 0x3F));
  *lo = (unsigned char)(0x80 | (id & 0x7F));
}

inline unsigned Decode(unsigned char hi, unsigned char lo) {
  return (((unsigned)hi & 0x3F) << 7) | ((unsigned)lo & 0x7F);
}

// The key under which a MOBI link target is registered with the book: the
// href of a link whose target is raw markup offset `filepos`.
inline const char *HrefPrefix() { return "mobi#"; }

} // namespace mobi_link_token
