/*
    Serializes access to the shared Text (style, pen, margins, screen) between
    the async reflow worker and the UI thread.

    The parser reads Text::margin and Text::GetHeight() in every overflow
    decision. Status/HUD drawing changes both temporarily on the main thread,
    so without this lock one pagination decision can see the HUD geometry and
    paginate a row more than the renderer later accepts (issue #198).

    The worker holds the lock for a whole open job and offers it to the UI at
    spine boundaries (YieldToUi). The UI never blocks: it uses TryLockForUi and
    skips its drawing when the worker is busy, retrying on a later frame.
*/

#pragma once

#if defined(__3DS__)
#include <3ds.h>
#else
#include <mutex>
#include <thread>
#include <chrono>
#endif

namespace text_access {

#if defined(__3DS__)
struct Backend {
  LightLock lock;
  Backend() { LightLock_Init(&lock); }
  void Lock() { LightLock_Lock(&lock); }
  bool TryLock() { return LightLock_TryLock(&lock) == 0; }
  void Unlock() { LightLock_Unlock(&lock); }
  static void SleepOneMs() { svcSleepThread(1000000LL); }
};
#else
struct Backend {
  std::mutex lock;
  void Lock() { lock.lock(); }
  bool TryLock() { return lock.try_lock(); }
  void Unlock() { lock.unlock(); }
  static void SleepOneMs() {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
};
#endif

struct State {
  Backend backend;
  volatile int ui_waiting;
  State() : ui_waiting(0) {}
};

inline State &GetState() {
  static State state;
  return state;
}

// True on the thread that currently holds the parse side of the lock.
inline bool &ThreadHoldsParseLock() {
  static thread_local bool held = false;
  return held;
}

// Worker thread: take the shared Text for one parse job. Blocks.
inline void LockForParse() {
  GetState().backend.Lock();
  ThreadHoldsParseLock() = true;
}

inline void UnlockForParse() {
  if (!ThreadHoldsParseLock())
    return;
  ThreadHoldsParseLock() = false;
  GetState().backend.Unlock();
}

// Worker thread, at a unit boundary: let a UI thread that was turned away take
// the Text, then continue. No-op on any thread that is not the parse holder.
inline void YieldToUi() {
  if (!ThreadHoldsParseLock())
    return;
  State &s = GetState();
  ThreadHoldsParseLock() = false;
  s.backend.Unlock();
  // The UI polls once per frame; give it a bit more than a frame to arrive.
  for (int i = 0; i < 24 && s.ui_waiting; i++)
    Backend::SleepOneMs();
  s.backend.Lock();
  ThreadHoldsParseLock() = true;
}

// UI thread: never blocks. False means a parse owns the Text; the caller must
// not touch it and should try again on a later frame.
inline bool TryLockForUi() {
  State &s = GetState();
  if (s.backend.TryLock()) {
    s.ui_waiting = 0;
    return true;
  }
  s.ui_waiting = 1;
  return false;
}

inline void UnlockForUi() { GetState().backend.Unlock(); }

} // namespace text_access
