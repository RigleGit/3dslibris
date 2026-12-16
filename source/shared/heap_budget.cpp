#include "shared/heap_budget.h"

#include <3ds.h>
#include <malloc.h>

extern "C" u32 __ctru_heap_size;

namespace heap_budget {

uint64_t FreeBytes() {
  const u32 used = (u32)mallinfo().uordblks;
  return __ctru_heap_size > used ? __ctru_heap_size - used : 0;
}

} // namespace heap_budget
