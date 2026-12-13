#pragma once
#include_next <3ds.h>
#include <cstdlib>
static inline void *linearAlloc(size_t n) { return std::malloc(n); }
static inline void linearFree(void *p) { std::free(p); }
