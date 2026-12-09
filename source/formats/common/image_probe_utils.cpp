#include "formats/common/image_probe_utils.h"

#include "stb_image.h"

#include <algorithm>

namespace image_probe_utils {

bool ReadUntilImageInfo(ReadFn read, void *ctx, size_t entry_size,
                        size_t max_bytes, image_memory::Bytes *out) {
  if (!read || !out || entry_size == 0 || max_bytes == 0)
    return false;
  out->clear();

  static const size_t kSteps[] = {4 * 1024, 16 * 1024, 64 * 1024};
  const size_t limit = std::min(entry_size, max_bytes);
  size_t have = 0;
  for (size_t step = 0; step < sizeof(kSteps) / sizeof(kSteps[0]); ++step) {
    // The last step always extends to the limit, whatever its size.
    const size_t target =
        (step + 1 == sizeof(kSteps) / sizeof(kSteps[0]))
            ? limit
            : std::min(limit, kSteps[step]);
    if (target <= have)
      continue;
    if (!out->resize(target)) {
      out->clear();
      return false;
    }
    bool eof = false;
    while (have < target) {
      const int n = read(ctx, out->mutable_data() + have,
                         (unsigned int)(target - have));
      if (n < 0) {
        out->clear();
        return false;
      }
      if (n == 0) {
        eof = true;
        break;
      }
      have += (size_t)n;
    }
    out->resize(have);
    int w = 0, h = 0, c = 0;
    if (have > 0 &&
        stbi_info_from_memory(out->data(), (int)have, &w, &h, &c) != 0 &&
        w > 0 && h > 0)
      break;
    if (eof || have >= limit)
      break;
  }
  if (have == 0) {
    out->clear();
    return false;
  }
  return true;
}

} // namespace image_probe_utils
