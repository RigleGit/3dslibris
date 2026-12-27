#include "book/inline_image_layout.h"

#include "shared/aspect_fit_utils.h"
#include "shared/screen_dimensions.h"
#include "shared/text_render_layout_utils.h"
#include <algorithm>

namespace {

static int DivRoundNearest(int numer, int denom) {
  if (denom <= 0)
    return 0;
  return (numer + (denom / 2)) / denom;
}

static int DivRoundUp(int numer, int denom) {
  if (denom <= 0)
    return 0;
  return (numer + denom - 1) / denom;
}

static void FitWithinBoxNoUpscale(int src_w, int src_h, int max_w, int max_h,
                                  int *out_w, int *out_h) {
  if (!out_w || !out_h)
    return;
  src_w = aspect_fit_utils::ClampPositive(src_w, 1);
  src_h = aspect_fit_utils::ClampPositive(src_h, 1);
  max_w = aspect_fit_utils::ClampPositive(max_w, src_w);
  max_h = aspect_fit_utils::ClampPositive(max_h, src_h);

  int draw_w = src_w;
  int draw_h = src_h;
  if (draw_w > max_w || draw_h > max_h) {
    int scale_x = (max_w * 1024) / draw_w;
    int scale_y = (max_h * 1024) / draw_h;
    int scale = std::min(scale_x, scale_y);
    scale = std::max(1, scale);
    draw_w = std::max(1, (draw_w * scale + 512) / 1024);
    draw_h = std::max(1, (draw_h * scale + 512) / 1024);
  }

  *out_w = draw_w;
  *out_h = draw_h;
}

// True while the pen is on the first row. The row was placed with the letters
// in use when the screen opened, which may not be the current ones.
static bool IsAtScreenStart(const InlineImageLayoutRequest &req) {
  return !req.line_began && req.pen_x == req.margin_left &&
         req.pen_y < req.margin_top + 2 * req.line_height;
}

static void FillPageMode(const InlineImageLayoutRequest &req,
                         InlineImageLayoutPlan *plan) {
  plan->mode = INLINE_IMAGE_LAYOUT_PAGE;
  plan->consume_rest_of_screen = true;
  plan->vertical_space_after_draw = 0;
  plan->line_break_before = false;
  // PAGE placement uses the whole screen. Move past existing text on either
  // screen before emitting the image; committing afterwards would paint over it.
  plan->advance_before = !IsAtScreenStart(req);
  plan->page_breaks =
      (plan->advance_before && req.current_screen == 1) ? 1 : 0;

  int image_screen = req.current_screen;
  if (plan->advance_before)
    image_screen = 1 - req.current_screen;

  if (image_screen == 1) {
    plan->next_text_screen = 0;
    plan->page_breaks++;
  } else {
    plan->next_text_screen = 1;
  }
}

// Room for an image here and on the next screen.
struct ImageSpace {
  int line_height;
  int text_width;
  int limit_y;
  // First baseline an image could use here, and on a fresh screen.
  int baseline;
  int fresh_baseline;
  int next_screen_width;
  int next_screen_height;
  int next_margin_bottom;
  int next_limit_y;
  // Lines that must stay with the image: its caption or the text after it.
  int text_after;
  // Tallest image that leaves that text on the same screen.
  int max_height_with_text;
  int next_max_height_with_text;
  // Height limits of an image across the text, and of a small one.
  int wide_max_height;
  int small_max_height;
};

static ImageSpace MeasureSpace(const InlineImageLayoutRequest &req) {
  ImageSpace space;
  space.line_height = aspect_fit_utils::ClampPositive(req.line_height, 16);
  const int screen_width = aspect_fit_utils::ClampPositive(
      req.screen_width, screen_dims::kTopScreenWidthPx);
  const int screen_height = aspect_fit_utils::ClampPositive(
      req.screen_height, screen_dims::kTopScreenHeightPx);
  const int line_step = space.line_height + req.linespacing;
  space.text_width =
      std::max(1, screen_width - req.margin_left - req.margin_right);
  space.limit_y = screen_height - req.margin_bottom;
  space.baseline = req.pen_y + (req.line_began ? line_step : 0);
  space.fresh_baseline = req.margin_top + space.line_height;
  space.next_screen_width =
      req.next_screen_width > 0 ? req.next_screen_width : screen_width;
  space.next_screen_height =
      req.next_screen_height > 0
          ? req.next_screen_height
          : text_render_layout_utils::ReadingScreenHeightPx(
                1 - req.current_screen);
  space.next_margin_bottom = req.next_margin_bottom >= 0
                                 ? req.next_margin_bottom
                                 : req.margin_bottom;
  space.next_limit_y = space.next_screen_height - space.next_margin_bottom;
  space.text_after =
      std::max(2, req.follow_text_lines > 0 ? req.follow_text_lines : 3) *
      line_step;
  space.max_height_with_text =
      space.limit_y - space.baseline - req.linespacing - space.text_after;
  space.next_max_height_with_text = space.next_limit_y - space.fresh_baseline -
                                    req.linespacing - space.text_after;
  space.wide_max_height =
      std::min(12 * space.line_height, (screen_height * 3) / 5);
  space.small_max_height = std::min(8 * space.line_height, screen_height / 3);
  return space;
}

static bool IsLeadingParagraph(const InlineImageLayoutRequest &req) {
  return req.image_context == INLINE_IMAGE_CONTEXT_LEADING_PARAGRAPH;
}

static bool HasCaption(const InlineImageLayoutRequest &req) {
  return req.image_context == INLINE_IMAGE_CONTEXT_FIGURE_WITH_CAPTION;
}

// Applies the author's width (e.g. width="9.38%" on the img tag).
static InlineImageMetadata LimitToAuthorWidth(
    const InlineImageLayoutRequest &req, const ImageSpace &space,
    InlineImageMetadata image) {
  if (req.author_max_width_px <= 0)
    return image;
  const int max_width = std::min(req.author_max_width_px, space.text_width);
  if (image.width > max_width) {
    image.height = std::max(1, (image.height * max_width) / image.width);
    image.width = max_width;
  }
  return image;
}

// A large portrait image near the top of the screen is treated as a full-page
// cover. We allow up to 3 line heights of vertical slack so that CSS top-margin
// on a container element (introduced in v2.7.0 publisher parity) does not
// prevent the image from reaching page mode. The same slack applies across:
// a body or container margin (Calibre's `margin: 0 5pt`) indents the pen.
// Those rows must be empty: a cover is painted over the whole screen.
static bool IsCoverAtScreenStart(const InlineImageLayoutRequest &req,
                                 const ImageSpace &space,
                                 const InlineImageMetadata &image,
                                 int own_width) {
  const int slack = 3 * space.line_height;
  return !req.line_began && !req.screen_shows_content &&
         req.pen_x >= req.margin_left &&
         req.pen_x <= req.margin_left + slack &&
         req.pen_y <= req.margin_top + slack &&
         image.height >= (image.width * 5) / 4 &&
         image.height >= 8 * space.line_height &&
         // A narrow list symbol or ornament is not one.
         own_width * 2 >= space.text_width;
}

static InlineImageLayoutPlan PlanPage(const InlineImageLayoutRequest &req) {
  InlineImageLayoutPlan plan{};
  FillPageMode(req, &plan);
  return plan;
}

static InlineImageLayoutPlan PlanCover(const InlineImageLayoutRequest &req) {
  InlineImageLayoutPlan plan = PlanPage(req);
  if (req.current_screen == 0) {
    // Near-start covers should stay on the current left screen even when
    // tiny CSS/whitespace offsets make IsAtScreenStart() false.
    plan.advance_before = false;
    plan.page_breaks = 0;
    plan.next_text_screen = 1;
  }
  return plan;
}

// Inline is reserved for genuinely small images inside text. If the image is
// the first/only paragraph content, keep it as a block so ornaments and
// separators get their own centered line and vertical space.
static bool PlanInline(const InlineImageLayoutRequest &req,
                       const ImageSpace &space,
                       const InlineImageMetadata &image,
                       InlineImageLayoutPlan *plan) {
  if (IsLeadingParagraph(req) && req.author_max_width_px > 0)
    return false;
  const int small = 3 * space.line_height;
  const bool thin_ornament =
      image.height <= std::max(1, space.line_height / 2) &&
      image.width <= small;
  const int height = thin_ornament ? image.height : space.line_height;
  const int width =
      std::max(1, DivRoundNearest(image.width * height, image.height));
  if (image.height > small || width > small || width > space.text_width)
    return false;

  *plan = InlineImageLayoutPlan{};
  plan->mode = INLINE_IMAGE_LAYOUT_INLINE;
  plan->draw_width = width;
  plan->draw_height = height;
  plan->next_text_screen = req.current_screen;
  plan->line_break_before =
      space.text_width - std::max(0, req.pen_x - req.margin_left) < width;
  return true;
}

// A band is an image on its own lines, with text above and below.
enum BandKind {
  BAND_NONE,
  BAND_WIDE,      // at least three times wider than tall
  BAND_SMALL,     // small block: ornament, icon, first image of a paragraph
  BAND_CAPTIONED, // figure, or first image of a screen, kept with its text
  BAND_WITH_TEXT, // fits across the text and leaves room for prose
  BAND_MEDIUM,    // fits across the text
};

struct BandChoice {
  BandKind kind;
  bool leaves_room_for_text;
  // Figure that fits, large enough, with its caption on this screen.
  bool figure_fits_here;
  // Image that must wait for the next screen to be readable.
  bool waits;
};

// A wide band kept with its text may shrink a little to stay on this screen,
// but not below half the height it would have on the next one.
static bool WideBandIsSqueezed(const InlineImageLayoutRequest &req,
                               const ImageSpace &space,
                               const InlineImageMetadata &image) {
  if (req.author_max_width_px > 0 || IsAtScreenStart(req) ||
      (!IsLeadingParagraph(req) && !HasCaption(req)) ||
      space.next_max_height_with_text <= 0)
    return false;
  int width = 0, height = 0;
  FitWithinBoxNoUpscale(
      image.width, image.height, space.text_width,
      std::min(space.wide_max_height, space.next_max_height_with_text), &width,
      &height);
  return space.max_height_with_text < (height + 1) / 2;
}

static BandChoice ChooseBand(const InlineImageLayoutRequest &req,
                             const ImageSpace &space,
                             const InlineImageMetadata &image) {
  BandChoice choice = {};
  const int line = space.line_height;
  const int full_width_height =
      DivRoundUp(image.height * space.text_width, image.width);
  const bool figure = HasCaption(req);

  // Compare with a fresh screen before squeezing a large figure into leftover
  // space. Keep at least half that fitted height (or two text lines), bounded
  // by the image's own size so authored small figures/ornaments stay small.
  int next_width = 0, next_height = 0;
  if (figure && space.next_max_height_with_text > 0)
    FitWithinBoxNoUpscale(
        image.width, image.height,
        std::max(1, space.next_screen_width - req.margin_left -
                        req.margin_right),
        space.next_max_height_with_text, &next_width, &next_height);
  int min_figure_height = std::max(2 * line, 24);
  if (next_height > 0)
    min_figure_height = std::min(
        next_height, std::max(min_figure_height, (next_height + 1) / 2));
  choice.figure_fits_here =
      figure && space.max_height_with_text >= min_figure_height;
  choice.waits = figure && !choice.figure_fits_here && next_height > 0 &&
                 !IsAtScreenStart(req);
  const bool figure_fits_somewhere =
      choice.figure_fits_here ||
      (figure && space.next_max_height_with_text >= min_figure_height);

  const bool starts_text =
      IsLeadingParagraph(req) ||
      (req.current_screen == 0 && IsAtScreenStart(req));
  const int small = (IsLeadingParagraph(req) ? 8 : 6) * line;
  // MOBI photo inserts often arrive as plain <img> blocks without enough
  // structural context to be classified as figures. If the image scaled to the
  // text width still leaves room for follow-up prose on this or the next
  // screen, treat it as a band instead of forcing page mode.
  // Bands are not upscaled, so a narrow picture takes only its own height.
  const int band_height =
      image.width > space.text_width ? full_width_height : image.height;
  choice.leaves_room_for_text =
      band_height <= std::max(space.max_height_with_text,
                              space.next_max_height_with_text);

  if (image.width >= image.height * 3 &&
      full_width_height <= space.wide_max_height)
    choice.kind = BAND_WIDE;
  else if (image.width <= small && image.height <= small)
    choice.kind = BAND_SMALL;
  else if (figure_fits_somewhere ||
           (!figure && starts_text && space.max_height_with_text >= 5 * line))
    choice.kind = BAND_CAPTIONED;
  else if (choice.leaves_room_for_text)
    choice.kind = BAND_WITH_TEXT;
  else if (band_height <= space.wide_max_height)
    choice.kind = BAND_MEDIUM;
  else
    choice.kind = BAND_NONE;
  if (choice.kind == BAND_WIDE && WideBandIsSqueezed(req, space, image))
    choice.waits = true;
  return choice;
}

static void SizeBand(const InlineImageLayoutRequest &req,
                     const ImageSpace &space, const InlineImageMetadata &image,
                     const BandChoice &choice, int *width, int *height) {
  int max_width = space.text_width;
  int max_height = 0;
  switch (choice.kind) {
  case BAND_WIDE:
    if (req.author_max_width_px > 0) {
      // Honor author's explicit small width; don't stretch to full text width.
      max_width = std::min(req.author_max_width_px, space.text_width);
      max_height = space.wide_max_height;
    } else if (IsLeadingParagraph(req) || HasCaption(req)) {
      // Keep some room for follow-up text/caption on start-of-entry bands.
      // Otherwise certain wide images end up visually isolated on their own
      // reading screen when full-width scaling consumes most vertical space.
      max_height = std::min(space.wide_max_height,
                            std::max(1, space.max_height_with_text));
    } else {
      *width = space.text_width;
      *height = std::max(
          1, DivRoundUp(image.height * space.text_width, image.width));
      return;
    }
    break;
  case BAND_SMALL:
    max_height = space.small_max_height;
    break;
  case BAND_CAPTIONED:
    max_height = choice.figure_fits_here ? space.max_height_with_text
                                         : space.next_max_height_with_text;
    break;
  case BAND_WITH_TEXT:
    max_height =
        std::max(space.max_height_with_text, space.next_max_height_with_text);
    break;
  default:
    max_height = space.wide_max_height;
    break;
  }
  FitWithinBoxNoUpscale(image.width, image.height, max_width, max_height, width,
                        height);
}

static void SetBandSize(const InlineImageLayoutRequest &req, int width,
                        int height, InlineImageLayoutPlan *plan) {
  plan->draw_width = width;
  plan->draw_height = height;
  plan->vertical_space_after_draw = height + req.linespacing;
}

static InlineImageLayoutPlan PlanWithoutGap(const InlineImageLayoutRequest &req,
                                            const InlineImageMetadata &meta);

// Reuse the complete fresh-screen plan, including PAGE classification and
// small-block limits. Pagination and later drawing must consume the same space.
// This can recurse once: the destination is at screen start.
static InlineImageLayoutPlan PlanOnNextScreen(
    const InlineImageLayoutRequest &req, const ImageSpace &space,
    const InlineImageMetadata &meta) {
  InlineImageLayoutRequest next = req;
  next.current_screen = 1 - req.current_screen;
  next.screen_width = space.next_screen_width;
  next.screen_height = space.next_screen_height;
  next.margin_bottom = space.next_margin_bottom;
  next.next_screen_width = aspect_fit_utils::ClampPositive(
      req.screen_width, screen_dims::kTopScreenWidthPx);
  next.next_screen_height = aspect_fit_utils::ClampPositive(
      req.screen_height, screen_dims::kTopScreenHeightPx);
  next.next_margin_bottom = req.margin_bottom;
  next.pen_x = req.margin_left;
  next.pen_y = space.fresh_baseline;
  next.line_began = false;
  next.screen_shows_content = false;
  next.top_gap = 0;
  InlineImageLayoutPlan plan = PlanWithoutGap(next, meta);
  plan.advance_before = true;
  plan.page_breaks += req.current_screen == 1 ? 1 : 0;
  return plan;
}

// True when the text after the band would be pushed off this screen and both
// fit on the next one. Only from the first screen: from the second it would
// push the image to the next spread. Wide landscape bands (e.g. chapter art)
// stay, because moving them often separates them from their own text.
static bool ShouldMoveWithText(const InlineImageLayoutRequest &req,
                               const ImageSpace &space,
                               const BandChoice &choice, int width,
                               int height) {
  if (req.current_screen != 0 || IsAtScreenStart(req) ||
      choice.kind == BAND_WIDE || width >= (height * 5) / 4)
    return false;
  if (!IsLeadingParagraph(req) && !HasCaption(req) &&
      !choice.leaves_room_for_text)
    return false;
  return space.limit_y - (space.baseline + height) < space.text_after &&
         space.fresh_baseline + height + req.linespacing + space.text_after <=
             space.next_limit_y;
}

static InlineImageLayoutPlan PlanBand(const InlineImageLayoutRequest &req,
                                      const ImageSpace &space,
                                      const InlineImageMetadata &image,
                                      const InlineImageMetadata &meta,
                                      const BandChoice &choice) {
  if (choice.waits)
    return PlanOnNextScreen(req, space, meta);

  int width = 0, height = 0;
  SizeBand(req, space, image, choice, &width, &height);
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  plan.line_break_before = req.line_began;
  plan.next_text_screen = req.current_screen;
  SetBandSize(req, width, height, &plan);

  const auto fits_here = [&]() {
    return space.baseline + height + req.linespacing <= space.limit_y;
  };
  if (fits_here())
    return ShouldMoveWithText(req, space, choice, width, height)
               ? PlanOnNextScreen(req, space, meta)
               : plan;

  // On the right/second screen, do not push a figure+caption to the next
  // spread's left screen just to preserve a larger image. Try shrinking the
  // figure band to the current screen's available figure box first.
  if (req.current_screen == 1 && choice.figure_fits_here) {
    FitWithinBoxNoUpscale(image.width, image.height, space.text_width,
                          space.max_height_with_text, &width, &height);
    if (fits_here()) {
      SetBandSize(req, width, height, &plan);
      return plan;
    }
  }
  if (space.fresh_baseline + height + req.linespacing <= space.next_limit_y)
    return PlanOnNextScreen(req, space, meta);
  return PlanPage(req);
}

static InlineImageLayoutPlan PlanWithoutGap(const InlineImageLayoutRequest &req,
                                            const InlineImageMetadata &meta) {
  if (!meta.ok || meta.width <= 0 || meta.height <= 0)
    return PlanPage(req);

  const ImageSpace space = MeasureSpace(req);
  const InlineImageMetadata image = LimitToAuthorWidth(req, space, meta);
  if (IsCoverAtScreenStart(req, space, image, meta.width))
    return PlanCover(req);
  InlineImageLayoutPlan plan;
  if (PlanInline(req, space, image, &plan))
    return plan;
  const BandChoice band = ChooseBand(req, space, image);
  return band.kind == BAND_NONE ? PlanPage(req)
                                : PlanBand(req, space, image, meta, band);
}

} // namespace

// Every choice is made without the gap, so it can never move a picture to
// another screen; the picture gives up rows only when both do not fit.
InlineImageLayoutPlan PlanInlineImageLayout(const InlineImageLayoutRequest &req,
                                            const InlineImageMetadata &meta) {
  InlineImageLayoutPlan plan = PlanWithoutGap(req, meta);
  if (req.top_gap <= 0 || plan.mode != INLINE_IMAGE_LAYOUT_BAND ||
      plan.advance_before)
    return plan;
  const ImageSpace space = MeasureSpace(req);
  const int over = space.baseline + req.top_gap + plan.draw_height +
                   req.linespacing - space.limit_y;
  if (over > 0) {
    const int height =
        std::max(1, plan.draw_height - std::min(over, req.top_gap));
    plan.draw_width =
        std::max(1, DivRoundNearest(plan.draw_width * height,
                                    plan.draw_height));
    plan.draw_height = height;
  }
  plan.top_gap = req.top_gap;
  plan.vertical_space_after_draw =
      req.top_gap + plan.draw_height + req.linespacing;
  return plan;
}

void ApplyFloatImageLayoutOverride(InlineImageLayoutPlan *plan, bool line_began,
                                   int linespacing) {
  if (!plan || plan->mode != INLINE_IMAGE_LAYOUT_INLINE)
    return;

  plan->mode = INLINE_IMAGE_LAYOUT_BAND;
  plan->line_break_before = line_began;
  plan->advance_before = false;
  plan->consume_rest_of_screen = false;
  plan->vertical_space_after_draw =
      plan->draw_height + std::max(0, linespacing);
}
