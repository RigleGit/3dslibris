#ifndef DSLIBRIS_SHARED_DEFERRED_RELAYOUT_UTILS_H
#define DSLIBRIS_SHARED_DEFERRED_RELAYOUT_UTILS_H

#include <list>

#include "book/layout_reflow.h"

namespace deferred_relayout_utils {

struct OpenRelayoutPlan {
  bool has_remap;
  int mapped_position;
  std::list<int> mapped_bookmarks;

  OpenRelayoutPlan()
      : has_remap(false), mapped_position(0), mapped_bookmarks() {}
};

inline OpenRelayoutPlan
BuildOpenRelayoutPlan(bool needs_relayout, int old_page_count,
                      int old_position, int current_page_count,
                      const std::list<int> &old_bookmarks) {
  OpenRelayoutPlan plan;
  if (!needs_relayout)
    return plan;

  plan.has_remap = true;
  plan.mapped_position = layout_reflow::RemapPageIndexApprox(
      old_position, old_page_count, current_page_count);
  plan.mapped_bookmarks = layout_reflow::RemapBookmarksApprox(
      old_bookmarks, old_page_count, current_page_count);
  return plan;
}

} // namespace deferred_relayout_utils

#endif
