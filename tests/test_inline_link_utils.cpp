#include "reader/inline_link_utils.h"
#include "shared/text_token_constants.h"

#include <cstdio>
#include <cstdlib>
#include <stdint.h>
#include <string>
#include <vector>

namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

void ExpectEq(const char *label, const std::string &actual,
              const std::string &expected) {
  if (actual != expected) {
    Fail(std::string(label) + ": expected \"" + expected + "\", got \"" +
         actual + "\"");
  }
}

void ExpectEq(const char *label, int actual, int expected) {
  if (actual != expected) {
    Fail(std::string(label) + ": expected " + std::to_string(expected) +
         ", got " + std::to_string(actual));
  }
}

void ExpectTrue(const char *label, bool value) {
  if (!value)
    Fail(std::string(label) + ": expected true");
}

void ExpectFalse(const char *label, bool value) {
  if (value)
    Fail(std::string(label) + ": expected false");
}

void TestResolveInternalHref() {
  using namespace inline_link_utils;

  ExpectEq("same doc fragment", ResolveInternalHref("OPS/ch1.xhtml", "#part-2"),
           "OPS/ch1.xhtml#part-2");
  ExpectEq("relative doc fragment",
           ResolveInternalHref("OPS/ch1.xhtml", "sub/ch2.xhtml#frag"),
           "OPS/sub/ch2.xhtml#frag");
  ExpectEq("relative doc no fragment",
           ResolveInternalHref("OPS/ch1.xhtml", "../nav.xhtml"),
           "nav.xhtml");
  ExpectEq("empty href rejected", ResolveInternalHref("OPS/ch1.xhtml", ""), "");
  ExpectEq("external href rejected",
           ResolveInternalHref("OPS/ch1.xhtml", "https://example.com"), "");
  ExpectEq("data href rejected",
           ResolveInternalHref("OPS/ch1.xhtml", "data:text/plain,hi"), "");
}

void TestLinkNavigation() {
  using namespace inline_link_utils;

  std::vector<LinkRect> rects;
  rects.push_back({10, 10, 40, 20});
  rects.push_back({60, 10, 90, 20});
  rects.push_back({10, 30, 40, 40});
  rects.push_back({60, 30, 90, 40});

  ExpectEq("right from top-left",
           FindNeighborIndex(rects, 0, INLINE_LINK_NAV_RIGHT), 1);
  ExpectEq("left from top-right",
           FindNeighborIndex(rects, 1, INLINE_LINK_NAV_LEFT), 0);
  ExpectEq("down from top-left",
           FindNeighborIndex(rects, 0, INLINE_LINK_NAV_DOWN), 2);
  ExpectEq("up from bottom-right",
           FindNeighborIndex(rects, 3, INLINE_LINK_NAV_UP), 1);
  ExpectEq("no left neighbor on edge",
           FindNeighborIndex(rects, 0, INLINE_LINK_NAV_LEFT), -1);
}

void TestLinkRectHelpers() {
  using namespace inline_link_utils;

  LinkRect rect = {5, 7, 15, 19};
  ExpectEq("center x", RectCenterX(rect), 10);
  ExpectEq("center y", RectCenterY(rect), 13);
  ExpectTrue("rect valid", IsValidRect(rect));
  ExpectFalse("rect invalid", IsValidRect({5, 5, 5, 10}));
}

void TestCountSelectableItemsInBuffer() {
  using namespace inline_link_utils;

  const uint32_t one_link[] = {'a', TEXT_LINK_START, 7, 'b', TEXT_LINK_END};
  ExpectEq("one link marker", (int)CountSelectableItemsInBuffer(one_link, 5), 1);

  const uint32_t two_links[] = {TEXT_LINK_START, 1, 'a', TEXT_LINK_END,
                                TEXT_LINK_START, 2, 'b', TEXT_LINK_END};
  ExpectEq("two link markers", (int)CountSelectableItemsInBuffer(two_links, 8), 2);

  const uint32_t incomplete_link[] = {'a', TEXT_LINK_START};
  ExpectEq("incomplete link marker ignored",
           (int)CountSelectableItemsInBuffer(incomplete_link, 2), 0);

  ExpectEq("empty buffer", (int)CountSelectableItemsInBuffer(NULL, 0), 0);
  const uint32_t mixed[] = {TEXT_LINK_START, 3, 'a', TEXT_IMAGE, 4,
      'b', TEXT_LINK_END, TEXT_IMAGE, 4};
  ExpectEq("text fragments and repeated linked images",
           (int)CountSelectableItemsInBuffer(mixed, 9), 4);
  const uint32_t parameters[] = {TEXT_FONT_SIZE, TEXT_LINK_START,
      TEXT_IMAGE_PLAN, TEXT_IMAGE, TEXT_IMAGE, TEXT_IMAGE, TEXT_HR_BOUNDS,
      TEXT_LINK_START, TEXT_IMAGE, TEXT_IMAGE};
  ExpectEq("parameters and truncated image are not targets",
           (int)CountSelectableItemsInBuffer(parameters, 10), 0);
  const uint32_t colors[] = {TEXT_LINK_START, 3, TEXT_COLOR, TEXT_COLOR_FLAG | 'a',
      'a', TEXT_BG_COLOR, TEXT_COLOR_FLAG | 'b', 'b', TEXT_LINK_END};
  ExpectEq("colour arguments are not text fragments",
           (int)CountSelectableItemsInBuffer(colors, 9), 1);
}

} // namespace

int main() {
  TestResolveInternalHref();
  TestLinkNavigation();
  TestLinkRectHelpers();
  TestCountSelectableItemsInBuffer();
  return 0;
}
