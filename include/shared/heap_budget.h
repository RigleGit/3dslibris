#pragma once

#include <stdint.h>

namespace heap_budget {

// Bytes malloc can still hand out. libctru reserves the whole application heap
// at startup, so osGetMemRegionFree says nothing about it: it only counts the
// memory left to the system. It also enters the kernel, where one such query
// ended in a panic (issue #200).
uint64_t FreeBytes();

} // namespace heap_budget
