#include "reader/deferred_relayout_utils.h"

#include <cstdlib>
#include <initializer_list>
#include <list>
#include <string>

namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

void ExpectTrue(const char *label, bool value) {
  if (!value)
    Fail(std::string(label) + ": expected true");
}

void ExpectFalse(const char *label, bool value) {
  if (value)
    Fail(std::string(label) + ": expected false");
}

void ExpectEqualInt(const char *label, int actual, int expected) {
  if (actual != expected) {
    Fail(std::string(label) + ": expected " + std::to_string(expected) +
         ", got " + std::to_string(actual));
  }
}

void ExpectListEq(const char *label, const std::list<int> &actual,
                  std::initializer_list<int> expected) {
  std::list<int> expected_list(expected);
  if (actual != expected_list) {
    Fail(std::string(label) + ": unexpected bookmark remap");
  }
}

void TestPlanRemapsAtOnce() {
  deferred_relayout_utils::OpenRelayoutPlan plan =
      deferred_relayout_utils::BuildOpenRelayoutPlan(true, 100, 50, 25,
                                                     std::list<int>{10, 50});
  ExpectTrue("remap planned", plan.has_remap);
  ExpectEqualInt("position remapped", plan.mapped_position, 12);
  ExpectListEq("bookmarks remapped", plan.mapped_bookmarks, {2, 12});
}

void TestNoPlanWhenRelayoutNotNeeded() {
  deferred_relayout_utils::OpenRelayoutPlan plan =
      deferred_relayout_utils::BuildOpenRelayoutPlan(false, 100, 50, 25,
                                                     std::list<int>{10, 50});
  ExpectFalse("no remap pending", plan.has_remap);
}

} // namespace

int main() {
  TestPlanRemapsAtOnce();
  TestNoPlanWhenRelayoutNotNeeded();
  return 0;
}
