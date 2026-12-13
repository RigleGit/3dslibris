#pragma once

#include <cstdint>

typedef std::uint8_t u8;
typedef std::uint16_t u16;
typedef std::uint32_t u32;
typedef std::uint64_t u64;

typedef void *Thread;

typedef struct {
  int stub;
} LightEvent;

typedef struct {
  long x;
  long y;
} FT_Vector;

typedef struct {
  u16 px;
  u16 py;
} touchPosition;

#ifdef DSLIBRIS_TEST_CLOCK
extern long long dslibris_test_clock;
extern long long dslibris_test_clock_step;
static inline long long osGetTime(void) {
  dslibris_test_clock += dslibris_test_clock_step;
  return dslibris_test_clock;
}
#else
static inline long long osGetTime(void) { return 0; }
#endif
static inline bool &TestHomeAllowedState() {
  static bool allowed = true;
  return allowed;
}
static inline bool aptIsHomeAllowed() { return TestHomeAllowedState(); }
static inline void aptSetHomeAllowed(bool allowed) {
  TestHomeAllowedState() = allowed;
}

// Opt-in libctru key bits (tests that define their own KEY_* must not set this).
#ifdef DSLIBRIS_STUB_KEYS
enum {
  KEY_A = 1u << 0,
  KEY_B = 1u << 1,
  KEY_DRIGHT = 1u << 4,
  KEY_DLEFT = 1u << 5,
  KEY_DUP = 1u << 6,
  KEY_DDOWN = 1u << 7,
  KEY_CPAD_DOWN = 1u << 29,
  KEY_CPAD_UP = 1u << 28,
  KEY_CPAD_RIGHT = 1u << 30,
  KEY_CPAD_LEFT = 1u << 31,
};
#endif
