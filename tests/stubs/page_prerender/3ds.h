#pragma once
#include <cstddef>
#include <cstdint>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define MEMREGION_ALL 0
extern unsigned region_queries;
extern u64 region_free;
inline u64 osGetMemRegionFree(int) {
  region_queries++;
  return region_free;
}
inline u64 osGetTime() { return 0; }
inline void APT_CheckNew3DS(bool *out) { *out = true; }
