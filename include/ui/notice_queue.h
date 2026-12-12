#pragma once
// Ordered queue of modal library notices: the SD card notice first, then the
// release notes shown once per version. Header-only like sd_space_monitor.h.
#include "shared/sd_space_monitor.h"
#include <string>

#include "app/version.h"

namespace notice_queue {
enum Kind { kNone, kSdSpace, kReleaseNotes };

inline bool &ReleaseNotesPendingFlag() {
  static bool pending = false;
  return pending;
}
inline void SetReleaseNotesPending(bool pending) {
  ReleaseNotesPendingFlag() = pending;
}
inline bool ShouldShowReleaseNotes(const std::string &last_seen,
                                   const char *version) {
  return last_seen != version;
}
// Returns the notice to show now (SD first) and its text; kNone when empty.
inline Kind Current(std::string *text) {
  if (sd_space_monitor::PeekPending(text))
    return kSdSpace;
  if (ReleaseNotesPendingFlag()) {
    if (text)
      *text = RELEASE_NOTES_SHORT;
    return kReleaseNotes;
  }
  return kNone;
}
inline bool HasPending() { return Current(NULL) != kNone; }
// Dismisses the current notice and returns which kind it was.
inline Kind DismissCurrent() {
  const Kind kind = Current(NULL);
  if (kind == kSdSpace)
    sd_space_monitor::Dismiss();
  else if (kind == kReleaseNotes)
    ReleaseNotesPendingFlag() = false;
  return kind;
}
} // namespace notice_queue
