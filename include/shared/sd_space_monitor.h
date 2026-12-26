#pragma once
// Session-wide SD space / slow-write tracking. Header-only so host tests that
// link writers do not need platform code; the app installs the free-space
// query at startup.
#include "shared/sd_space_policy.h"
#include <string>

namespace sd_space_monitor {
typedef bool (*QueryFn)(uint64_t *free_bytes, uint64_t *total_bytes);

struct State {
  QueryFn query = nullptr;
  unsigned slow_writes = 0;
  bool shown = false;
  bool pending = false;
  std::string message;
  uint64_t free_bytes = 0, total_bytes = 0;
  sd_space_policy::Notice last = sd_space_policy::NoNotice;
};
inline State &Get() {
  static State state;
  return state;
}
inline void SetQuery(QueryFn fn) { Get().query = fn; }
// Call with the duration of any single cache/prefs write.
inline void NoteWrite(unsigned long long elapsed_ms) {
  if (elapsed_ms > sd_space_policy::kSlowWriteMs)
    ++Get().slow_writes;
}
// Too little room to spare: a new cache may have to take any other one. The
// same limits as the "almost full" notice; unknown space does not count.
inline bool SpaceIsShort() {
  return sd_space_policy::IsLowSpace(Get().free_bytes, Get().total_bytes);
}
// True when new cache files should reuse stale ones instead of allocating:
// the card is low on space or a write was already slow this session.
inline bool ShouldRecycle() {
  const State &s = Get();
  return s.slow_writes > 0 || SpaceIsShort();
}
// Re-queries free space and decides whether a notice becomes pending.
// Returns true when the query ran.
inline bool Evaluate() {
  State &s = Get();
  bool queried = false;
  if (s.query)
    queried = s.query(&s.free_bytes, &s.total_bytes);
  if (!queried) {
    s.free_bytes = s.total_bytes = 0;
  }
  const sd_space_policy::Notice notice = sd_space_policy::Decide(
      s.free_bytes, s.total_bytes, s.slow_writes, s.shown);
  s.last = notice;
  if (notice != sd_space_policy::NoNotice) {
    char text[128];
    sd_space_policy::Message(notice, s.free_bytes, text, sizeof(text));
    s.message = text;
    s.pending = true;
    s.shown = true;
  }
  return queried;
}
// Library reads the pending notice on each redraw until Dismiss().
inline bool PeekPending(std::string *out) {
  const State &s = Get();
  if (!s.pending)
    return false;
  if (out)
    *out = s.message;
  return true;
}
// Called when the user leaves the library (opens a book).
inline void Dismiss() { Get().pending = false; }
// Reads and clears the pending notice; returns false when nothing pending.
inline bool TakePending(std::string *out) {
  State &s = Get();
  if (!s.pending)
    return false;
  s.pending = false;
  if (out)
    *out = s.message;
  return true;
}
} // namespace sd_space_monitor
