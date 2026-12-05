#include "ui/font_memory_policy.h"
#include "test_assert.h"

int main() {
  using namespace font_memory;
  const uint32_t MB = 1024u * 1024u;
  test::ExpectTrue("c", ShouldLoadIntoMemory(true, 400 * 1024, 0, 64 * MB));
  test::ExpectFalse("c", ShouldLoadIntoMemory(false, 400 * 1024, 0, 64 * MB));
  test::ExpectFalse("c", ShouldLoadIntoMemory(true, 0, 0, 64 * MB));
  // 4.5 MB fallback never fits the 2 MB cap.
  test::ExpectFalse("c", ShouldLoadIntoMemory(true, 4500 * 1024, 0, 64 * MB));
  // Cap is total, not per file.
  test::ExpectTrue("c", ShouldLoadIntoMemory(true, 400 * 1024, kMaxTotalBytes - 400 * 1024, 64 * MB));
  test::ExpectFalse("c", ShouldLoadIntoMemory(true, 400 * 1024, kMaxTotalBytes - 399 * 1024, 64 * MB));
  // Margin of 16 MB must remain after the copy.
  test::ExpectTrue("c", ShouldLoadIntoMemory(true, 400 * 1024, 0, 16 * MB + 400 * 1024));
  test::ExpectFalse("c", ShouldLoadIntoMemory(true, 400 * 1024, 0, 16 * MB + 400 * 1024 - 1));
  test::ExpectFalse("c", ShouldLoadIntoMemory(true, 1, 0, 8 * MB));
  printf("test_font_memory_policy OK\n");
  return 0;
}
