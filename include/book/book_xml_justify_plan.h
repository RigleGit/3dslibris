#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "shared/text_layout_utils.h"

namespace book_xml_text_emit {

struct FlowEmitMetrics;

struct JustifyPlan {
  // First unit of each continuation line. A word boundary skips collapsed
  // spaces, while a discretionary break points to the suffix of the word.
  static const size_t kMaxWords = 128;
  uint16_t breaks[kMaxWords];
  size_t count = 0;
};

// Marks legal breaks after each glyph of [start, end), relative to start.
// The caller supplies end - start zeroed bytes for breaks.
size_t CollectHyphenationBreaks(
    const std::vector<text_layout_utils::ShapedGlyph> &run, size_t start,
    size_t end, const FlowEmitMetrics &metrics, uint8_t *breaks);

// Builds a replacement only when it improves on greedy wrapping. The caller
// supplies the effective, guarded right edge for the entire paragraph.
bool BuildJustifyPlan(
    const std::vector<text_layout_utils::ShapedGlyph> &run,
    const FlowEmitMetrics &metrics, int right_edge, JustifyPlan *out);

} // namespace book_xml_text_emit
