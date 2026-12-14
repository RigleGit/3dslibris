#pragma once

#include "book/inline_image_layout.h"

void ResetBookInlineImageStubState();
void ConfigureBookInlineImageStub(const InlineImageMetadata &meta,
                                  const InlineImageLayoutPlan &plan,
                                  bool plan_result);

// When enabled, the configured plan moves to the next screen unless the pen
// is at (left, top_y) with no line begun, as the real planner does for block
// images at a screen start.
void ConfigureBookInlineImageStubAdvanceUnlessAtTop(bool enabled, int left,
                                                    int top_y);

void ConfigureBookInlineImageDrawBounds(const InlineImageDrawBounds &bounds);
