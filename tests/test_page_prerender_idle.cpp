// Issue #200: an idle reader checked the free memory on each frame, long after
// both screens were converted. Asking the kernel for it (osGetMemRegionFree) is
// no longer possible here at all: the 3ds.h stub does not declare it.
#include "reader/page_prerender.h"

#include <cstdio>
#include <cstdlib>

#include "book/book.h"
#include "reader/page_prerender_policy.h"
#include "shared/app_flow_utils.h"
#include "shared/heap_budget.h"
#include "ui/text.h"

static unsigned budget_queries = 0;
static uint64_t free_heap = 64u * 1024u * 1024u;

namespace heap_budget {
uint64_t FreeBytes() {
  budget_queries++;
  return free_heap;
}
} // namespace heap_budget

namespace app_flow_utils {
bool IsPageBookmarked(const std::list<unsigned short> &, unsigned short) {
  return false;
}
} // namespace app_flow_utils

#define EXPECT(cond)                                                          \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);     \
      std::exit(1);                                                           \
    }                                                                         \
  } while (0)

int main() {
  Book book;
  u32 tokens[4] = {'a', 'b', 'c', 'd'};
  book.page.buf = tokens;
  book.page.length = 4;
  Text text;

  // Render decides on memory once; the idle frames after it never ask again.
  EXPECT(page_prerender::Render(nullptr, &book, &text, 1));
  EXPECT(budget_queries == 1);
  for (int frame = 0; frame < 600; frame++)
    page_prerender::ConvertStep(nullptr, &text);
  EXPECT(text.left_conversions == 1);
  EXPECT(text.right_conversions == 1);
  EXPECT(budget_queries == 1);

  // A failed conversion is not retried, nor does it bring the query back.
  text.preconvert_ok = false;
  EXPECT(page_prerender::Render(nullptr, &book, &text, 2));
  for (int frame = 0; frame < 600; frame++)
    page_prerender::ConvertStep(nullptr, &text);
  EXPECT(text.left_conversions == 2);
  EXPECT(text.right_conversions == 2);
  EXPECT(budget_queries == 2);

  // The wide top surface still holds the conversion back.
  text.preconvert_ok = true;
  EXPECT(page_prerender::Render(nullptr, &book, &text, 3));
  text.wide_top = true;
  page_prerender::ConvertStep(nullptr, &text);
  EXPECT(text.left_conversions == 2);
  text.wide_top = false;
  page_prerender::ConvertStep(nullptr, &text);
  EXPECT(text.left_conversions == 3);

  // Low memory is still refused where the surfaces are allocated.
  free_heap = page_prerender::kMinFreeBytes - 1;
  EXPECT(!page_prerender::Render(nullptr, &book, &text, 4));
  page_prerender::ConvertStep(nullptr, &text);
  EXPECT(text.right_conversions == 2);

  page_prerender::Release();
  std::puts("page_prerender_idle: ok");
  return 0;
}
