#pragma once
#include <stdint.h>
typedef uint64_t u64;
static inline int archive_getmtime(const char *, u64 *) { return -1; }
