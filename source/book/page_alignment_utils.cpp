#include "book/page_alignment_utils.h"

#include "book/inline_image_layout.h"
#include "shared/text_token_constants.h"
#include "shared/text_token_utils.h"

namespace page_alignment_utils {

namespace {

enum TextStyleId {
  kTextStyleRegular = 0,
  kTextStyleBold = 1,
  kTextStyleItalic = 2,
  kTextStyleBoldItalic = 3,
  kTextStyleMono = 5,
  kTextStyleMonoBold = 6,
  kTextStyleMonoItalic = 7,
  kTextStyleMonoBoldItalic = 8,
};

unsigned char ResolveTextStyle(bool bold, bool italic, bool mono) {
  if (mono && bold && italic)
    return kTextStyleMonoBoldItalic;
  if (mono && bold)
    return kTextStyleMonoBold;
  if (mono && italic)
    return kTextStyleMonoItalic;
  if (mono)
    return kTextStyleMono;
  if (bold && italic)
    return kTextStyleBoldItalic;
  if (bold)
    return kTextStyleBold;
  if (italic)
    return kTextStyleItalic;
  return kTextStyleRegular;
}

// Width of the picture whose TEXT_IMAGE_PLAN is at `at`, when it shares the
// line with text; -1 for a picture on rows of its own.
int InlinePictureWidth(const uint32_t *buf, size_t length, size_t at) {
  if (at + 3 >= length)
    return -1;
  InlineImageLayoutPlan plan{};
  DecodeInlineImagePlan(buf + at + 1, 0, &plan);
  return plan.mode == INLINE_IMAGE_LAYOUT_INLINE ? plan.draw_width : -1;
}

} // namespace

int MeasureAlignedLineWidth(const uint32_t *buf, size_t length, size_t start,
                            bool bold, bool italic, bool mono,
                            MeasureGlyphFn measure, void *ctx) {
  if (!buf || !measure || start >= length)
    return 0;

  int line_width = 0;
  // Space the pen leaves after a picture, counted once something follows it.
  int picture_gap = 0;
  bool in_line_picture = false;
  bool scan_bold = bold;
  bool scan_italic = italic;
  bool scan_mono = mono;

  for (size_t scan = start; scan < length;
       scan = text_token_utils::NextToken(buf, length, scan)) {
    const uint32_t sc = buf[scan];
    if (sc == '\n')
      break;

    switch (sc) {
    case TEXT_BOLD_ON:
      scan_bold = true;
      continue;
    case TEXT_BOLD_OFF:
      scan_bold = false;
      continue;
    case TEXT_ITALIC_ON:
      scan_italic = true;
      continue;
    case TEXT_ITALIC_OFF:
      scan_italic = false;
      continue;
    case TEXT_MONO_ON:
      scan_mono = true;
      continue;
    case TEXT_MONO_OFF:
      scan_mono = false;
      continue;
    case TEXT_UNDERLINE_ON:
    case TEXT_UNDERLINE_OFF:
    case TEXT_STRIKETHROUGH_ON:
    case TEXT_STRIKETHROUGH_OFF:
    case TEXT_SUPERSCRIPT_ON:
    case TEXT_SUPERSCRIPT_OFF:
    case TEXT_SUBSCRIPT_ON:
    case TEXT_SUBSCRIPT_OFF:
    case TEXT_OVERLINE_ON:
    case TEXT_OVERLINE_OFF:
    case TEXT_PRE_ON:
    case TEXT_PRE_OFF:
    case TEXT_IMAGE_LEADING_PARAGRAPH:
    case TEXT_IMAGE_FIGURE_WITH_CAPTION:
    case TEXT_IMAGE_CONTEXT_DEFAULT:
      continue;
    // Paragraph boundary tokens: stop measurement rather than scanning into the
    // next paragraph's characters (can happen when the inter-paragraph \n is
    // suppressed at the end of a screen due to no room for block spacing).
    case TEXT_PARAGRAPH_LEFT:
    case TEXT_PARAGRAPH_CENTER:
    case TEXT_PARAGRAPH_RIGHT:
    case TEXT_PARAGRAPH_JUSTIFY:
    case TEXT_PARAGRAPH_LTR:
    case TEXT_PARAGRAPH_RTL:
      return line_width;
    case TEXT_IMAGE_PLAN: {
      const int width = InlinePictureWidth(buf, length, scan);
      if (width < 0)
        return line_width;
      line_width += picture_gap + width;
      picture_gap =
          measure(' ', ResolveTextStyle(scan_bold, scan_italic, scan_mono), ctx);
      in_line_picture = true;
      continue;
    }
    case TEXT_IMAGE:
      if (!in_line_picture)
        return line_width;
      in_line_picture = false;
      continue;
    case TEXT_HR:
    case TEXT_HR_BOUNDS:
      return line_width;
    case TEXT_SCREEN_BREAK:
      // Text after the break is drawn on the other screen.
      if (line_width > 0)
        return line_width;
      continue;
    case TEXT_LINK_END:
    case TEXT_SOFT_WRAP:
      continue;
    default:
      if (text_token_utils::PayloadWords(sc) > 0)
        continue;
      if (sc < 32)
        return line_width;
      line_width +=
          picture_gap +
          measure(sc, ResolveTextStyle(scan_bold, scan_italic, scan_mono), ctx);
      picture_gap = 0;
      break;
    }
  }

  return line_width;
}

int MeasureFirstVisualLineWidth(const uint32_t *buf, size_t length, size_t start,
                                bool bold, bool italic, bool mono,
                                int available_width,
                                MeasureGlyphFn measure, void *ctx) {
  if (!buf || !measure || start >= length || available_width <= 0)
    return 0;

  int line_width = 0;
  int last_word_end_width = 0;
  int picture_gap = 0;
  bool in_line_picture = false;
  bool at_word_boundary = true;
  bool scan_bold = bold;
  bool scan_italic = italic;
  bool scan_mono = mono;

  for (size_t scan = start; scan < length;
       scan = text_token_utils::NextToken(buf, length, scan)) {
    const uint32_t sc = buf[scan];
    if (sc == '\n')
      break;

    switch (sc) {
    case TEXT_BOLD_ON:
      scan_bold = true;
      continue;
    case TEXT_BOLD_OFF:
      scan_bold = false;
      continue;
    case TEXT_ITALIC_ON:
      scan_italic = true;
      continue;
    case TEXT_ITALIC_OFF:
      scan_italic = false;
      continue;
    case TEXT_MONO_ON:
      scan_mono = true;
      continue;
    case TEXT_MONO_OFF:
      scan_mono = false;
      continue;
    case TEXT_UNDERLINE_ON:
    case TEXT_UNDERLINE_OFF:
    case TEXT_STRIKETHROUGH_ON:
    case TEXT_STRIKETHROUGH_OFF:
    case TEXT_SUPERSCRIPT_ON:
    case TEXT_SUPERSCRIPT_OFF:
    case TEXT_SUBSCRIPT_ON:
    case TEXT_SUBSCRIPT_OFF:
    case TEXT_OVERLINE_ON:
    case TEXT_OVERLINE_OFF:
    case TEXT_PRE_ON:
    case TEXT_PRE_OFF:
    case TEXT_IMAGE_LEADING_PARAGRAPH:
    case TEXT_IMAGE_FIGURE_WITH_CAPTION:
    case TEXT_IMAGE_CONTEXT_DEFAULT:
      continue;
    case TEXT_PARAGRAPH_LEFT:
    case TEXT_PARAGRAPH_CENTER:
    case TEXT_PARAGRAPH_RIGHT:
    case TEXT_PARAGRAPH_JUSTIFY:
    case TEXT_PARAGRAPH_LTR:
    case TEXT_PARAGRAPH_RTL:
      return line_width;
    case TEXT_IMAGE_PLAN: {
      const int width = InlinePictureWidth(buf, length, scan);
      if (width < 0 || line_width + picture_gap + width > available_width)
        return line_width;
      line_width += picture_gap + width;
      picture_gap =
          measure(' ', ResolveTextStyle(scan_bold, scan_italic, scan_mono), ctx);
      in_line_picture = true;
      at_word_boundary = false;
      continue;
    }
    case TEXT_IMAGE:
      if (!in_line_picture)
        return line_width;
      in_line_picture = false;
      continue;
    case TEXT_HR:
    case TEXT_HR_BOUNDS:
      return line_width;
    case TEXT_SCREEN_BREAK:
      // Text after the break is drawn on the other screen.
      if (line_width > 0)
        return line_width;
      continue;
    case TEXT_LINK_END:
    case TEXT_SOFT_WRAP:
      continue;
    default:
      if (text_token_utils::PayloadWords(sc) > 0)
        continue;
      if (sc < 32)
        return line_width;
      line_width += picture_gap;
      picture_gap = 0;
      {
        const int glyph_w =
            measure(sc, ResolveTextStyle(scan_bold, scan_italic, scan_mono), ctx);
        if (sc == ' ') {
          // Space marks a word boundary; record width of rendered content so far
          // (trailing spaces are not counted so centering ignores them).
          if (!at_word_boundary)
            last_word_end_width = line_width;
          at_word_boundary = true;
        } else {
          at_word_boundary = false;
        }
        if (line_width + glyph_w > available_width) {
          // This glyph would overflow the visual line.
          if (sc == ' ')
            return line_width;
          if (last_word_end_width > 0)
            return last_word_end_width;
          // No word boundary seen yet: hard-break, return what fits so far.
          return line_width;
        }
        line_width += glyph_w;
      }
      break;
    }
  }

  return line_width;
}

JustifyLineScan ScanJustifyLine(const uint32_t *buf, size_t length,
                                size_t start, bool bold, bool italic,
                                bool mono, MeasureGlyphFn measure, void *ctx) {
  JustifyLineScan scan = {0, 0, false};
  if (!buf || !measure || start >= length)
    return scan;

  bool scan_bold = bold;
  bool scan_italic = italic;
  bool scan_mono = mono;
  bool seen_glyph = false;
  bool soft_wrap = false;
  int trailing_space = 0;
  int trailing_gaps = 0;

  for (size_t i = start; i < length;
       i = text_token_utils::NextToken(buf, length, i)) {
    const uint32_t c = buf[i];
    if (c == '\n') {
      scan.justifiable = soft_wrap && seen_glyph && scan.gaps > 0;
      return scan;
    }
    switch (c) {
    case TEXT_BOLD_ON: scan_bold = true; continue;
    case TEXT_BOLD_OFF: scan_bold = false; continue;
    case TEXT_ITALIC_ON: scan_italic = true; continue;
    case TEXT_ITALIC_OFF: scan_italic = false; continue;
    case TEXT_MONO_ON: scan_mono = true; continue;
    case TEXT_MONO_OFF: scan_mono = false; continue;
    case TEXT_UNDERLINE_ON:
    case TEXT_UNDERLINE_OFF:
    case TEXT_STRIKETHROUGH_ON:
    case TEXT_STRIKETHROUGH_OFF:
    case TEXT_SUPERSCRIPT_ON:
    case TEXT_SUPERSCRIPT_OFF:
    case TEXT_SUBSCRIPT_ON:
    case TEXT_SUBSCRIPT_OFF:
    case TEXT_OVERLINE_ON:
    case TEXT_OVERLINE_OFF:
    case TEXT_LINK_END:
    case TEXT_IMAGE_CONTEXT_DEFAULT:
      continue;
    case TEXT_UNDERLINE_STYLE:
    case TEXT_COLOR:
    case TEXT_BG_COLOR:
    case TEXT_LINK_START:
      continue;
    case TEXT_SOFT_WRAP:
      soft_wrap = true;
      continue;
    default:
      break;
    }
    // Anything else that is not a plain glyph (image, rule, pre, font size or
    // pen changes, RTL, paragraph markers) makes the line unsafe to stretch.
    if (c < 32 || c >= 0x110000)
      return scan;
    soft_wrap = false;
    const int advance =
        measure(c, ResolveTextStyle(scan_bold, scan_italic, scan_mono), ctx);
    if (c == ' ') {
      if (seen_glyph) {
        trailing_space += advance;
        ++trailing_gaps;
      }
      continue;
    }
    scan.width += trailing_space + advance;
    scan.gaps += trailing_gaps;
    trailing_space = 0;
    trailing_gaps = 0;
    seen_glyph = true;
  }
  return scan;
}

bool ComputeJustifySpacing(int line_width, int available, int gaps,
                           int max_extra_per_gap, int *base, int *remainder) {
  if (base)
    *base = 0;
  if (remainder)
    *remainder = 0;
  if (!base || !remainder || gaps <= 0 || available <= line_width)
    return false;
  const int extra = available - line_width;
  if (max_extra_per_gap > 0 && extra > gaps * max_extra_per_gap)
    return false;
  *base = extra / gaps;
  *remainder = extra % gaps;
  return true;
}

int ComputeAlignedLineStartX(int base_margin_left, int base_margin_right,
                             int current_line_start_x, int display_width,
                             int line_width, int paragraph_align) {
  const int content_left = base_margin_left < 0 ? 0 : base_margin_left;
  int content_right = display_width - base_margin_right;
  if (content_right < content_left)
    content_right = content_left;
  const int available_width = content_right - content_left;
  if (available_width <= 0)
    return content_left;

  int x_offset = 0;
  if (paragraph_align == 1) {
    x_offset = (available_width - line_width) / 2;
  } else if (paragraph_align == 2) {
    x_offset = available_width - line_width;
  } else {
    return current_line_start_x > content_left ? current_line_start_x
                                               : content_left;
  }
  if (x_offset < 0)
    x_offset = 0;
  return content_left + x_offset;
}

uint8_t ResolveBandImageAlignMode(uint8_t explicit_align_mode,
                                  int paragraph_align) {
  if (explicit_align_mode != 0)
    return explicit_align_mode;
  if (paragraph_align == 2)
    return 2;
  return 0;
}

} // namespace page_alignment_utils
