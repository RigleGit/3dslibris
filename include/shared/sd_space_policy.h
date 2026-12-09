#pragma once
// Pure decision logic for the low-space / slow-write notice (no platform code).
#include <cstdint>
#include <cstdio>

namespace sd_space_policy {
constexpr uint64_t kLowFreeBytes = 2ull * 1024 * 1024 * 1024;
constexpr unsigned kLowFreePercent = 5;
constexpr unsigned long long kSlowWriteMs = 1000;

enum Notice { NoNotice = 0, LowSpace = 1, SlowWrite = 2 };

inline bool IsLowSpace(uint64_t free_bytes, uint64_t total_bytes) {
  if (total_bytes == 0)
    return false; // Unknown: never alert on a failed query.
  return free_bytes < kLowFreeBytes ||
         free_bytes * 100 < total_bytes * kLowFreePercent;
}

// Returns the notice to show now. Once per session: after one notice was
// shown, always NoNotice.
inline Notice Decide(uint64_t free_bytes, uint64_t total_bytes,
                     unsigned slow_writes, bool already_shown) {
  if (already_shown)
    return NoNotice;
  if (IsLowSpace(free_bytes, total_bytes))
    return LowSpace;
  return slow_writes ? SlowWrite : NoNotice;
}

inline void Message(Notice notice, uint64_t free_bytes, char *out,
                    size_t size) {
  if (!out || !size)
    return;
  out[0] = 0;
  if (notice == LowSpace) {
    const unsigned tenths = (unsigned)(free_bytes * 10 / (1024ull * 1024 * 1024));
    snprintf(out, size,
             "SD card almost full (%u.%u GB free). Opening books may be slow "
             "and saving their cache may fail. Free some space on the card.",
             tenths / 10, tenths % 10);
  } else if (notice == SlowWrite) {
    snprintf(out, size,
             "SD card is writing slowly. Opening books may be slow and saving "
            "their cache may fail. Free some space or check the card.");
  }
}
} // namespace sd_space_policy
