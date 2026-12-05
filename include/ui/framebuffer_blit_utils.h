#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "shared/orientation_utils.h"

namespace framebuffer_blit_utils {

struct DirtyRect {
  int x0;
  int y0;
  int x1;
  int y1;
  bool valid;
};

struct FramebufferGeometry {
  int stride;
  int phys_width;
  size_t byte_size;
};

struct PhysicalFramebufferSyncState {
  const uint8_t *slots[2];
  uint64_t slot_generations[2];
  DirtyRect pending_rects[2];
  bool full_copy[2];

  PhysicalFramebufferSyncState()
      : slots{nullptr, nullptr}, slot_generations{0, 0}, pending_rects{},
        full_copy{true, true} {}
};

inline int LogicalTextScreenHeight(bool is_left_screen) {
  return is_left_screen ? 400 : 320;
}

inline size_t LogicalTextScreenPixelCount(int logical_width,
                                          bool is_left_screen) {
  if (logical_width <= 0)
    return 0;
  return (size_t)logical_width *
         (size_t)LogicalTextScreenHeight(is_left_screen);
}

inline FramebufferGeometry MakeFramebufferGeometry(int fb_width, int fb_height) {
  FramebufferGeometry geometry;
  geometry.stride = std::min(fb_width, fb_height);
  geometry.phys_width = std::max(fb_width, fb_height);
  geometry.byte_size = (size_t)fb_width * (size_t)fb_height * 3u;
  return geometry;
}

inline int ResolvePhysicalFramebufferSlot(PhysicalFramebufferSyncState *state,
                                          const uint8_t *fb) {
  if (!state || !fb)
    return -1;

  for (int i = 0; i < 2; ++i) {
    if (state->slots[i] == fb)
      return i;
  }
  for (int i = 0; i < 2; ++i) {
    if (!state->slots[i]) {
      state->slots[i] = fb;
      state->slot_generations[i] = 0;
      state->pending_rects[i].valid = false;
      state->full_copy[i] = true;
      return i;
    }
  }

  state->slots[0] = fb;
  state->slot_generations[0] = 0;
  state->pending_rects[0].valid = false;
  state->full_copy[0] = true;
  return 0;
}

inline bool NeedsPhysicalFramebufferCopy(
    const PhysicalFramebufferSyncState &state, int slot,
    uint64_t cache_generation) {
  if (slot < 0 || slot >= 2)
    return true;
  return !state.slots[slot] || state.slot_generations[slot] != cache_generation;
}

inline void MarkPhysicalFramebufferCopied(PhysicalFramebufferSyncState *state,
                                          int slot, const uint8_t *fb,
                                          uint64_t cache_generation) {
  if (!state || slot < 0 || slot >= 2 || !fb)
    return;
  state->slots[slot] = fb;
  state->slot_generations[slot] = cache_generation;
  state->pending_rects[slot].valid = false;
  state->full_copy[slot] = false;
}

inline DirtyRect MakeDirtyRect(int x0, int y0, int x1, int y1) {
  DirtyRect rect = {x0, y0, x1, y1, x0 < x1 && y0 < y1};
  return rect;
}

inline void ExpandDirtyRect(DirtyRect *dst, int x0, int y0, int x1, int y1,
                            int max_width, int max_height) {
  if (!dst || max_width <= 0 || max_height <= 0)
    return;

  x0 = std::max(0, std::min(max_width, x0));
  y0 = std::max(0, std::min(max_height, y0));
  x1 = std::max(0, std::min(max_width, x1));
  y1 = std::max(0, std::min(max_height, y1));
  if (x0 >= x1 || y0 >= y1)
    return;

  if (!dst->valid) {
    *dst = MakeDirtyRect(x0, y0, x1, y1);
    return;
  }

  dst->x0 = std::min(dst->x0, x0);
  dst->y0 = std::min(dst->y0, y0);
  dst->x1 = std::max(dst->x1, x1);
  dst->y1 = std::max(dst->y1, y1);
  dst->valid = true;
}

// Accumulate changes until each physical buffer has received them. A buffer
// skipped for several presents needs the union, not only the latest frame.
inline void AccumulatePhysicalFramebufferDamage(
    PhysicalFramebufferSyncState *state, const DirtyRect &rect,
    int logical_width, int logical_height, bool partial) {
  if (!state)
    return;
  for (int i = 0; i < 2; ++i) {
    if (!partial || !rect.valid) {
      state->full_copy[i] = true;
      state->pending_rects[i].valid = false;
    } else if (!state->full_copy[i]) {
      ExpandDirtyRect(&state->pending_rects[i], rect.x0, rect.y0, rect.x1,
                       rect.y1, logical_width, logical_height);
    }
  }
}

// Maps a logical pixel to its byte offset in the physical framebuffer, whose
// layout follows the libctru convention: column-major with `stride` (the short
// 240px axis) per column. Portrait orientations rotate the logical page 90°
// onto the panel; landscape only flips the vertical axis.
inline size_t PhysicalOffsetBytes(const FramebufferGeometry &geometry, int sx,
                                  int sy, unsigned char orientation) {
  int dx, dy;
  if (orientation_utils::IsLandscape(orientation)) {
    dx = sx;
    dy = geometry.stride - 1 - sy;
  } else if (orientation_utils::IsTurnedRight(orientation)) {
    dx = sy;
    dy = sx;
  } else {
    dx = geometry.phys_width - 1 - sy;
    dy = geometry.stride - 1 - sx;
  }
  return ((size_t)dx * (size_t)geometry.stride + (size_t)dy) * 3u;
}

// Logical x spans the long physical axis in landscape and the short one in
// portrait; logical y spans the other. Clamp accordingly so wide landscape
// rows are not truncated at the 240px stride.
inline int MaxConvertibleLogicalX(const FramebufferGeometry &geometry,
                                  int logical_width,
                                  unsigned char orientation) {
  const int limit = orientation_utils::IsLandscape(orientation)
                        ? geometry.phys_width
                        : geometry.stride;
  return std::min(logical_width, limit);
}

inline int MaxConvertibleLogicalY(const FramebufferGeometry &geometry,
                                  int logical_height,
                                  unsigned char orientation) {
  const int limit = orientation_utils::IsLandscape(orientation)
                        ? geometry.stride
                        : geometry.phys_width;
  return std::min(logical_height, limit);
}

// Copy contiguous physical column spans from the already converted cache.
// Wide top-screen surfaces keep the full-copy path in the caller.
inline void CopyLogicalRectFromPhysicalBgr888(
    uint8_t *dst, const uint8_t *src, const FramebufferGeometry &geometry,
    int logical_width, int logical_height, unsigned char orientation,
    const DirtyRect &rect) {
  const int x0 = std::max(0, rect.x0);
  const int y0 = std::max(0, rect.y0);
  const int x1 = std::min(rect.x1, MaxConvertibleLogicalX(
                                     geometry, logical_width, orientation));
  const int y1 = std::min(rect.y1, MaxConvertibleLogicalY(
                                     geometry, logical_height, orientation));
  if (!dst || !src || !rect.valid || geometry.stride <= 0 ||
      x0 >= x1 || y0 >= y1)
    return;
  const size_t column_bytes = (size_t)geometry.stride * 3u;
  const size_t a = PhysicalOffsetBytes(geometry, x0, y0, orientation);
  const size_t b = PhysicalOffsetBytes(geometry, x1 - 1, y1 - 1, orientation);
  const size_t col0 = std::min(a / column_bytes, b / column_bytes);
  const size_t col1 = std::max(a / column_bytes, b / column_bytes);
  const size_t row0 = std::min(a % column_bytes, b % column_bytes);
  const size_t row1 = std::max(a % column_bytes, b % column_bytes);
  if (row0 == 0 && row1 + 3u == column_bytes) {
    const size_t offset = col0 * column_bytes;
    memcpy(dst + offset, src + offset, (col1 - col0 + 1u) * column_bytes);
    return;
  }
  for (size_t col = col0; col <= col1; ++col) {
    const size_t offset = col * column_bytes + row0;
    memcpy(dst + offset, src + offset, row1 - row0 + 3u);
  }
}

// Wide mode doubles physical horizontal density without changing UI geometry.
// Native wide bitmaps already span 800 samples and are copied one-for-one.
inline void StoreLogicalPixel(uint8_t *dst, const FramebufferGeometry &geometry,
                               uint16_t pixel, int sx, int sy,
                               int logical_width, int logical_height,
                               unsigned char orientation, bool preserve_white = false) {
  const bool landscape = orientation_utils::IsLandscape(orientation);
  const int long_axis = landscape ? logical_width : logical_height;
  const int density = geometry.phys_width == 800 && long_axis == 400 ? 2 : 1;
  for (int sample = 0; sample < density; ++sample) {
    const int px = landscape ? sx * density + sample : sx;
    const int py = landscape ? sy : sy * density + sample;
    const size_t off = PhysicalOffsetBytes(geometry, px, py, orientation);
    if (preserve_white && pixel == 0xFFFF) {
      dst[off] = dst[off + 1] = dst[off + 2] = 0xFF;
      continue;
    }
    dst[off] = (uint8_t)((pixel & 0x1F) << 3);
    dst[off + 1] = (uint8_t)(((pixel >> 5) & 0x3F) << 2);
    dst[off + 2] = (uint8_t)(((pixel >> 11) & 0x1F) << 3);
  }
}

// Ordinary/native-density surfaces write contiguous physical spans. Landscape
// uses short row tiles so strided source reads can reuse nearby cache lines.
inline void ConvertLogicalRgb565RegionToPhysicalBgr888(
    uint8_t *dst, const FramebufferGeometry &geometry, const uint16_t *src,
    int src_stride, int x0, int y0, int x1, int y1,
    unsigned char orientation, bool preserve_white) {
  if (orientation_utils::IsLandscape(orientation)) {
    const int kTileRows = 16;
    for (int tile_y = y0; tile_y < y1; tile_y += kTileRows) {
      const int tile_end = std::min(y1, tile_y + kTileRows);
      for (int sx = x0; sx < x1; ++sx) {
        uint8_t *out = dst +
            ((size_t)sx * geometry.stride + geometry.stride - tile_end) * 3u;
        for (int sy = tile_end - 1; sy >= tile_y; --sy, out += 3) {
          const uint16_t pixel = src[(size_t)sy * src_stride + sx];
          if (preserve_white && pixel == 0xFFFF) {
            out[0] = out[1] = out[2] = 0xFF;
          } else {
            out[0] = (uint8_t)((pixel & 0x1F) << 3);
            out[1] = (uint8_t)(((pixel >> 5) & 0x3F) << 2);
            out[2] = (uint8_t)(((pixel >> 11) & 0x1F) << 3);
          }
        }
      }
    }
  } else if (orientation_utils::IsTurnedRight(orientation)) {
    for (int sy = y0; sy < y1; ++sy) {
      const uint16_t *row = src + (size_t)sy * src_stride;
      uint8_t *out = dst + ((size_t)sy * geometry.stride + x0) * 3u;
      for (int sx = x0; sx < x1; ++sx, out += 3) {
        const uint16_t pixel = row[sx];
        if (preserve_white && pixel == 0xFFFF) {
          out[0] = out[1] = out[2] = 0xFF;
        } else {
          out[0] = (uint8_t)((pixel & 0x1F) << 3);
          out[1] = (uint8_t)(((pixel >> 5) & 0x3F) << 2);
          out[2] = (uint8_t)(((pixel >> 11) & 0x1F) << 3);
        }
      }
    }
  } else {
    for (int sy = y1 - 1; sy >= y0; --sy) {
      const uint16_t *row = src + (size_t)sy * src_stride;
      uint8_t *out = dst +
          ((size_t)(geometry.phys_width - 1 - sy) * geometry.stride +
           geometry.stride - x1) * 3u;
      for (int sx = x1 - 1; sx >= x0; --sx, out += 3) {
        const uint16_t pixel = row[sx];
        if (preserve_white && pixel == 0xFFFF) {
          out[0] = out[1] = out[2] = 0xFF;
        } else {
          out[0] = (uint8_t)((pixel & 0x1F) << 3);
          out[1] = (uint8_t)(((pixel >> 5) & 0x3F) << 2);
          out[2] = (uint8_t)(((pixel >> 11) & 0x1F) << 3);
        }
      }
    }
  }
}

inline void ConvertLogicalRgb565ToPhysicalBgr888(
    uint8_t *dst, const FramebufferGeometry &geometry, const uint16_t *src,
    int src_stride, int logical_width, int logical_height,
    unsigned char orientation) {
  if (!dst || !src || geometry.stride <= 0 || geometry.phys_width <= 0 ||
      geometry.byte_size == 0 || src_stride <= 0 || logical_width <= 0 ||
      logical_height <= 0) {
    return;
  }

  const int max_sy = MaxConvertibleLogicalY(geometry, logical_height, orientation);
  const int max_sx = MaxConvertibleLogicalX(geometry, logical_width, orientation);
  const bool double_density = geometry.phys_width == 800 &&
      (orientation_utils::IsLandscape(orientation) ? logical_width : logical_height) == 400;
  const size_t converted_bytes = (size_t)max_sx * (size_t)max_sy * 3u *
                                  (double_density ? 2u : 1u);
  // Partial logical surfaces still need white padding. A full surface
  // overwrites every destination byte, including doubled wide samples.
  if (converted_bytes != geometry.byte_size)
    std::memset(dst, 0xFF, geometry.byte_size);
  if (!double_density) {
    ConvertLogicalRgb565RegionToPhysicalBgr888(
        dst, geometry, src, src_stride, 0, 0, max_sx, max_sy, orientation, false);
    return;
  }
  for (int sy = 0; sy < max_sy; sy++) {
    for (int sx = 0; sx < max_sx; sx++) {
      const uint16_t pixel = src[(size_t)sy * (size_t)src_stride + (size_t)sx];
      StoreLogicalPixel(dst, geometry, pixel, sx, sy, logical_width,
                         logical_height, orientation);
    }
  }
}

inline void ConvertLogicalRgb565RectToPhysicalBgr888(
    uint8_t *dst, const FramebufferGeometry &geometry, const uint16_t *src,
    int src_stride, int logical_width, int logical_height,
    unsigned char orientation, const DirtyRect &dirty) {
  if (!dst || !src || !dirty.valid || geometry.stride <= 0 ||
      geometry.phys_width <= 0 || geometry.byte_size == 0 || src_stride <= 0 ||
      logical_width <= 0 || logical_height <= 0) {
    return;
  }

  const int max_sy = MaxConvertibleLogicalY(geometry, logical_height, orientation);
  const int max_sx = MaxConvertibleLogicalX(geometry, logical_width, orientation);
  const int y0 = std::max(0, std::min(max_sy, dirty.y0));
  const int y1 = std::max(0, std::min(max_sy, dirty.y1));
  const int x0 = std::max(0, std::min(max_sx, dirty.x0));
  const int x1 = std::max(0, std::min(max_sx, dirty.x1));
  if (x0 >= x1 || y0 >= y1)
    return;

  const bool double_density = geometry.phys_width == 800 &&
      (orientation_utils::IsLandscape(orientation) ? logical_width : logical_height) == 400;
  if (!double_density) {
    ConvertLogicalRgb565RegionToPhysicalBgr888(
        dst, geometry, src, src_stride, x0, y0, x1, y1, orientation, true);
    return;
  }

  for (int sy = y0; sy < y1; sy++) {
    for (int sx = x0; sx < x1; sx++) {
      const uint16_t pixel = src[(size_t)sy * (size_t)src_stride + (size_t)sx];
      StoreLogicalPixel(dst, geometry, pixel, sx, sy, logical_width,
                         logical_height, orientation, true);
    }
  }
}

// Identifies the framebuffer layout a converted cache was built for, so a
// cache converted ahead of time is only installed where the blit would have
// produced the same bytes.
struct PreconvertedKey {
  int fb_width;
  int fb_height;
  int logical_width;
  int logical_height;
  unsigned char orientation;
};

inline bool SamePreconvertedKey(const PreconvertedKey &a,
                                const PreconvertedKey &b) {
  return a.fb_width == b.fb_width && a.fb_height == b.fb_height &&
         a.logical_width == b.logical_width &&
         a.logical_height == b.logical_height &&
         a.orientation == b.orientation;
}

// Brings the converted cache up to date with a dirty logical surface.
// `preconverted` means the whole cache already holds the conversion of the
// whole surface (a full-rect conversion done ahead of time); damage recorded
// since then is a valid rect and is converted over it, exactly as it would be
// over a cache converted at blit time. Without a valid rect (and not
// preconverted) the whole surface is converted.
inline void ConvertDirtyScreenToCache(
    uint8_t *dst, const FramebufferGeometry &geometry, const uint16_t *src,
    int src_stride, int logical_width, int logical_height,
    unsigned char orientation, const DirtyRect &dirty, bool native_wide,
    bool preconverted) {
  if (preconverted && !dirty.valid && !native_wide)
    return;
  if (dirty.valid && !native_wide) {
    ConvertLogicalRgb565RectToPhysicalBgr888(dst, geometry, src, src_stride,
                                             logical_width, logical_height,
                                             orientation, dirty);
  } else {
    ConvertLogicalRgb565ToPhysicalBgr888(dst, geometry, src, src_stride,
                                         logical_width, logical_height,
                                         orientation);
  }
}

} // namespace framebuffer_blit_utils
