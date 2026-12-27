#pragma once

#include <stdint.h>

#include "shared/text_token_constants.h"

enum InlineImageLayoutMode {
  INLINE_IMAGE_LAYOUT_INLINE = 0,
  INLINE_IMAGE_LAYOUT_BAND,
  INLINE_IMAGE_LAYOUT_PAGE
};

enum InlineImageContext {
  INLINE_IMAGE_CONTEXT_DEFAULT = 0,
  INLINE_IMAGE_CONTEXT_LEADING_PARAGRAPH,
  INLINE_IMAGE_CONTEXT_FIGURE_WITH_CAPTION
};

// Exclusive bounds of pixels actually drawn, after screen clipping.
struct InlineImageDrawBounds {
  int x0, y0, x1, y1;
};

struct InlineImageMetadata {
  int width;
  int height;
  bool ok;
};

struct InlineImageLayoutRequest {
  int screen_width;
  int screen_height;
  int next_screen_height;
  int next_screen_width; // 0 falls back to the current width
  int margin_left;
  int margin_right;
  int margin_top;
  int margin_bottom;
  int next_margin_bottom;
  int line_height;
  int linespacing;
  int pen_x;
  int pen_y;
  bool line_began;
  bool screen_shows_content; // something is already above the picture
  InlineImageContext image_context;
  int current_screen;
  int follow_text_lines;
  int author_max_width_px; // 0 = no constraint; from width="X%" on img tag
  // Rows the tails of the line above need below the line spacing.
  int top_gap;
};

struct InlineImageLayoutPlan {
  InlineImageLayoutMode mode;
  int draw_width;
  int draw_height;
  bool line_break_before;
  bool advance_before;
  bool consume_rest_of_screen;
  int vertical_space_after_draw;
  int next_text_screen;
  int page_breaks;
  // Rows left empty above a band, for the tails of the letters over it.
  int top_gap;
};

InlineImageLayoutPlan PlanInlineImageLayout(const InlineImageLayoutRequest &req,
                                            const InlineImageMetadata &meta);
void ApplyFloatImageLayoutOverride(InlineImageLayoutPlan *plan, bool line_began,
                                   int linespacing);

// A picture in a page is TEXT_IMAGE_PLAN, the three words below, TEXT_IMAGE
// and the image id. Page::Draw obeys these words instead of planning again.
// TEXT_IMAGE_PLAN_FLAG keeps a size from reading as '\n' or another control
// code to code that looks back through a page.
enum { INLINE_IMAGE_TOKEN_WORDS = 6 };

// align: 0 follows the paragraph, 1 floats left, 2 floats right.
inline void EncodeInlineImageTokens(const InlineImageLayoutPlan &plan,
                                    unsigned align, unsigned image_id,
                                    uint32_t out[INLINE_IMAGE_TOKEN_WORDS]) {
  out[0] = TEXT_IMAGE_PLAN;
  out[1] = TEXT_IMAGE_PLAN_FLAG | ((unsigned)plan.top_gap << 4) |
           (align << 2) | (unsigned)plan.mode;
  out[2] = TEXT_IMAGE_PLAN_FLAG | (unsigned)plan.draw_width;
  out[3] = TEXT_IMAGE_PLAN_FLAG | (unsigned)plan.draw_height;
  out[4] = TEXT_IMAGE;
  out[5] = image_id;
}

// Fills what drawing needs from the words after TEXT_IMAGE_PLAN and returns
// the alignment.
inline unsigned DecodeInlineImagePlan(const uint32_t *args, int linespacing,
                                      InlineImageLayoutPlan *plan) {
  const uint32_t value = TEXT_IMAGE_PLAN_FLAG - 1;
  *plan = InlineImageLayoutPlan{};
  plan->mode = (InlineImageLayoutMode)(args[0] & 3);
  plan->draw_width = (int)(args[1] & value);
  plan->draw_height = (int)(args[2] & value);
  plan->top_gap = (int)((args[0] & value) >> 4);
  if (plan->mode == INLINE_IMAGE_LAYOUT_BAND)
    plan->vertical_space_after_draw =
        plan->top_gap + plan->draw_height + linespacing;
  return (args[0] >> 2) & 3;
}
