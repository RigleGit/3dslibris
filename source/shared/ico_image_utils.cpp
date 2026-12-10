/*
    3dslibris - ico_image_utils.cpp
    Windows .ico reader. All input is untrusted: every offset and length is
    checked against the real data size using 64-bit arithmetic, and the
    decoded dimensions are capped before anything is allocated.
*/

#include "shared/ico_image_utils.h"

#include <cstdint>
#include <new>

namespace ico_image_utils {

namespace {

const size_t kHeaderSize = 6;
const size_t kDirEntrySize = 16;
const size_t kDibHeaderSize = 40;

unsigned Le16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }

uint32_t Le32(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

unsigned Blend(unsigned c, unsigned alpha) {
  return (c * alpha + 255u * (255u - alpha) + 127u) / 255u;
}

bool ValidDepth(unsigned bpp) {
  return bpp == 1 || bpp == 4 || bpp == 8 || bpp == 24 || bpp == 32;
}

} // namespace

bool IsIco(const unsigned char *data, size_t size) {
  if (!data || size < kHeaderSize)
    return false;
  if (Le16(data) != 0 || Le16(data + 2) != 1)
    return false;
  const uint64_t count = Le16(data + 4);
  return count >= 1 && kHeaderSize + count * kDirEntrySize <= (uint64_t)size;
}

bool HasPngSignature(const unsigned char *data, size_t size) {
  static const unsigned char sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  if (!data || size < sizeof(sig))
    return false;
  for (size_t i = 0; i < sizeof(sig); ++i)
    if (data[i] != sig[i])
      return false;
  return true;
}

size_t ParseDirectory(const unsigned char *data, size_t size,
                      std::vector<Entry> *entries) {
  if (!entries)
    return 0;
  entries->clear();
  if (!IsIco(data, size))
    return 0;
  const size_t count = Le16(data + 4);
  const uint64_t payload_start = kHeaderSize + (uint64_t)count * kDirEntrySize;
  for (size_t i = 0; i < count && entries->size() < kMaxEntries; ++i) {
    const unsigned char *d = data + kHeaderSize + i * kDirEntrySize;
    const uint64_t length = Le32(d + 8);
    const uint64_t offset = Le32(d + 12);
    if (length == 0 || offset < payload_start || offset + length > (uint64_t)size)
      continue;
    Entry e;
    e.width = d[0] ? d[0] : 256;
    e.height = d[1] ? d[1] : 256;
    e.bpp = (int)Le16(d + 6);
    e.offset = (size_t)offset;
    e.size = (size_t)length;
    // Insertion sort: largest area first, then deeper colour.
    size_t at = entries->size();
    entries->push_back(e);
    while (at > 0) {
      const Entry &prev = (*entries)[at - 1];
      const long area = (long)e.width * e.height;
      const long prev_area = (long)prev.width * prev.height;
      if (prev_area > area || (prev_area == area && prev.bpp >= e.bpp))
        break;
      (*entries)[at] = prev;
      --at;
    }
    (*entries)[at] = e;
  }
  return entries->size();
}

unsigned char *DecodeDib(const unsigned char *data, size_t size,
                         const Entry &entry, int *width, int *height) {
  if (!data || !width || !height)
    return NULL;
  if (entry.size < kDibHeaderSize || (uint64_t)entry.offset + entry.size > (uint64_t)size)
    return NULL;
  const unsigned char *dib = data + entry.offset;
  const uint64_t avail = entry.size;

  if (Le32(dib) != kDibHeaderSize)
    return NULL;
  const int32_t raw_w = (int32_t)Le32(dib + 4);
  const int32_t raw_h = (int32_t)Le32(dib + 8);
  const unsigned bpp = Le16(dib + 14);
  const uint32_t compression = Le32(dib + 16);
  const uint32_t colors_used = Le32(dib + 32);
  // The height field covers the XOR bitmap and the AND mask.
  if (raw_w < 1 || raw_w > kMaxDibDimension || raw_h < 2 ||
      raw_h > 2 * kMaxDibDimension || (raw_h & 1) || compression != 0 ||
      !ValidDepth(bpp))
    return NULL;
  const int w = raw_w;
  const int h = raw_h / 2;

  uint64_t palette_count = 0;
  if (bpp <= 8) {
    palette_count = colors_used ? colors_used : (1u << bpp);
    if (palette_count > (1u << bpp))
      return NULL;
  } else if (colors_used <= 256) {
    palette_count = colors_used; // an unused table may still precede the pixels
  } else {
    return NULL;
  }
  const uint64_t palette_at = kDibHeaderSize;
  const uint64_t pixels_at = palette_at + palette_count * 4;
  const uint64_t xor_stride = (((uint64_t)w * bpp + 31) / 32) * 4;
  const uint64_t and_stride = (((uint64_t)w + 31) / 32) * 4;
  const uint64_t xor_size = xor_stride * (uint64_t)h;
  const uint64_t and_at = pixels_at + xor_size;
  const uint64_t and_size = and_stride * (uint64_t)h;
  if (pixels_at > avail || xor_size > avail - pixels_at)
    return NULL;
  const bool has_mask = and_size <= avail - and_at;
  // 32 bpp icons carry alpha and may omit the mask; others cannot.
  if (!has_mask && bpp != 32)
    return NULL;

  const unsigned char *palette = dib + palette_at;
  const unsigned char *xor_bits = dib + pixels_at;
  const unsigned char *and_bits = dib + and_at;

  bool use_alpha = false;
  if (bpp == 32) {
    for (int y = 0; y < h && !use_alpha; ++y) {
      const unsigned char *row = xor_bits + (uint64_t)y * xor_stride;
      for (int x = 0; x < w; ++x)
        if (row[x * 4 + 3]) {
          use_alpha = true;
          break;
        }
    }
  }

  unsigned char *rgb = new (std::nothrow) unsigned char[(size_t)w * h * 3];
  if (!rgb)
    return NULL;
  for (int y = 0; y < h; ++y) {
    // Rows are stored bottom-up.
    const uint64_t src_row = (uint64_t)(h - 1 - y);
    const unsigned char *row = xor_bits + src_row * xor_stride;
    const unsigned char *mask_row = and_bits + src_row * and_stride;
    unsigned char *out = rgb + (size_t)y * w * 3;
    for (int x = 0; x < w; ++x) {
      unsigned r, g, b, alpha = 255;
      if (bpp <= 8) {
        const unsigned per_byte = 8 / bpp;
        const unsigned shift = 8 - bpp * (1 + (unsigned)x % per_byte);
        const unsigned idx = (row[(unsigned)x / per_byte] >> shift) & ((1u << bpp) - 1);
        if (idx >= palette_count) {
          delete[] rgb;
          return NULL;
        }
        b = palette[idx * 4];
        g = palette[idx * 4 + 1];
        r = palette[idx * 4 + 2];
      } else {
        const unsigned char *p = row + (size_t)x * (bpp / 8);
        b = p[0];
        g = p[1];
        r = p[2];
        if (use_alpha)
          alpha = p[3];
      }
      if (!use_alpha && has_mask && ((mask_row[x >> 3] >> (7 - (x & 7))) & 1))
        alpha = 0;
      out[x * 3] = (unsigned char)Blend(r, alpha);
      out[x * 3 + 1] = (unsigned char)Blend(g, alpha);
      out[x * 3 + 2] = (unsigned char)Blend(b, alpha);
    }
  }
  *width = w;
  *height = h;
  return rgb;
}

} // namespace ico_image_utils
