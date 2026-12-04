#include "formats/common/jpeg_scan_utils.h"

namespace jpeg_scan_utils {
namespace {

const unsigned char kMarkerPrefix = 0xFF;
const unsigned char kSoi = 0xD8;
const unsigned char kEoi = 0xD9;
const unsigned char kSos = 0xDA;
const unsigned char kSofProgressiveHuffman = 0xC2;
const int kMaxComponents = 4;

inline bool IsRestartMarker(unsigned char marker) {
  return marker >= 0xD0 && marker <= 0xD7;
}

// SOF0..SOF15 except DHT (C4), JPG (C8) and DAC (CC).
inline bool IsStartOfFrame(unsigned char marker) {
  return marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 &&
         marker != 0xC8 && marker != 0xCC;
}

inline size_t ReadU16(const unsigned char *p) {
  return ((size_t)p[0] << 8) | (size_t)p[1];
}

// Entropy-coded data ends at the first marker that is neither a stuffed zero
// byte nor a restart marker. Returns `size` when the data runs to the end.
size_t FindScanEnd(const unsigned char *data, size_t size, size_t pos) {
  while (pos < size) {
    if (data[pos] != kMarkerPrefix) {
      ++pos;
      continue;
    }
    size_t next = pos + 1;
    while (next < size && data[next] == kMarkerPrefix)
      ++next; // fill bytes before a marker
    if (next >= size)
      return size;
    const unsigned char marker = data[next];
    if (marker == 0x00 || IsRestartMarker(marker)) {
      pos = next + 1;
      continue;
    }
    return pos;
  }
  return size;
}

} // namespace

bool BuildProgressiveDcOnlyJpeg(const unsigned char *data, size_t size,
                                std::vector<unsigned char> *out) {
  if (!out)
    return false;
  out->clear();
  if (!data || size < 4 || data[0] != kMarkerPrefix || data[1] != kSoi)
    return false;

  std::vector<unsigned char> result;
  result.reserve(size / 4);
  result.push_back(kMarkerPrefix);
  result.push_back(kSoi);

  bool progressive = false;
  bool dropped_ac_scan = false;
  int component_count = 0;
  unsigned char component_ids[kMaxComponents] = {0, 0, 0, 0};
  bool component_has_dc[kMaxComponents] = {false, false, false, false};

  size_t pos = 2;
  while (pos < size) {
    if (data[pos] != kMarkerPrefix)
      return false;
    while (pos + 1 < size && data[pos + 1] == kMarkerPrefix)
      ++pos; // fill bytes between segments
    if (pos + 1 >= size)
      return false;
    const unsigned char marker = data[pos + 1];
    if (marker == kEoi)
      break;
    if (marker == kSoi || IsRestartMarker(marker) || marker == 0x01 ||
        marker == 0x00)
      return false; // not valid between segments of a single frame

    if (pos + 4 > size)
      return false;
    const size_t length = ReadU16(data + pos + 2);
    if (length < 2 || pos + 2 + length > size)
      return false;
    const unsigned char *segment = data + pos;
    const size_t header_end = pos + 2 + length;

    if (IsStartOfFrame(marker)) {
      if (marker != kSofProgressiveHuffman || progressive || length < 8)
        return false; // baseline, arithmetic, lossless or a second frame
      component_count = segment[9];
      if (component_count < 1 || component_count > kMaxComponents ||
          length != 8u + 3u * (size_t)component_count)
        return false;
      for (int i = 0; i < component_count; ++i)
        component_ids[i] = segment[10 + 3 * i];
      progressive = true;
      result.insert(result.end(), segment, data + header_end);
      pos = header_end;
      continue;
    }

    if (marker == kSos) {
      if (!progressive || length < 6)
        return false;
      const int scan_components = segment[4];
      if (scan_components < 1 || scan_components > kMaxComponents ||
          length != 6u + 2u * (size_t)scan_components)
        return false;
      const unsigned char spectral_start = segment[5 + 2 * scan_components];
      const unsigned char approx_high = segment[7 + 2 * scan_components] >> 4;
      const size_t scan_end = FindScanEnd(data, size, header_end);

      if (spectral_start == 0) {
        result.insert(result.end(), segment, data + scan_end);
        if (approx_high == 0) {
          for (int s = 0; s < scan_components; ++s) {
            const unsigned char id = segment[5 + 2 * s];
            for (int c = 0; c < component_count; ++c)
              if (component_ids[c] == id)
                component_has_dc[c] = true;
          }
        }
      } else {
        dropped_ac_scan = true;
      }
      pos = scan_end;
      continue;
    }

    // Tables, restart interval, APPn, COM and the like are kept verbatim.
    result.insert(result.end(), segment, data + header_end);
    pos = header_end;
  }

  if (!progressive || !dropped_ac_scan)
    return false;
  for (int c = 0; c < component_count; ++c)
    if (!component_has_dc[c])
      return false;

  result.push_back(kMarkerPrefix);
  result.push_back(kEoi);
  out->swap(result);
  return true;
}

} // namespace jpeg_scan_utils
