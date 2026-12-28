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

namespace {

// What the next glyph of the line is measured with.
struct LineFace {
  bool bold, italic, mono;
  unsigned char base; // 0 until known: the size already in force
  bool script;

  unsigned char Size() const {
    return script && base ? ScriptPixelSize(base) : base;
  }
};

// Takes the token if it changes the face or the size.
bool ApplyFaceToken(const uint32_t *buf, size_t length, size_t at,
                    LineFace *face) {
  switch (buf[at]) {
  case TEXT_BOLD_ON: face->bold = true; return true;
  case TEXT_BOLD_OFF: face->bold = false; return true;
  case TEXT_ITALIC_ON: face->italic = true; return true;
  case TEXT_ITALIC_OFF: face->italic = false; return true;
  case TEXT_MONO_ON: face->mono = true; return true;
  case TEXT_MONO_OFF: face->mono = false; return true;
  case TEXT_SUPERSCRIPT_ON:
  case TEXT_SUBSCRIPT_ON: face->script = true; return true;
  case TEXT_SUPERSCRIPT_OFF:
  case TEXT_SUBSCRIPT_OFF: face->script = false; return true;
  case TEXT_FONT_SIZE:
    if (at + 1 < length)
      face->base = (unsigned char)buf[at + 1];
    return true;
  default: return false;
  }
}

// Walks the line that starts at `start`, up to its '\n', the end of the page or
// the first token the visitor refuses. `glyph` gets each letter and space,
// `token` everything else that does not change the face; both return false to
// stop. Returns true if the walk ended at a '\n'.
template <class Visitor>
bool WalkLine(const uint32_t *buf, size_t length, size_t start, bool bold,
              bool italic, bool mono, LineSize size, MeasureGlyphFn measure,
              void *ctx, Visitor &visitor) {
  LineFace face = {bold, italic, mono, size.base, size.script};
  for (size_t scan = start; scan < length;
       scan = text_token_utils::NextToken(buf, length, scan)) {
    const uint32_t c = buf[scan];
    if (c == '\n')
      return true;
    if (ApplyFaceToken(buf, length, scan, &face))
      continue;
    const auto advance = [&](uint32_t cp) {
      return measure(cp, ResolveTextStyle(face.bold, face.italic, face.mono),
                     face.Size(), ctx);
    };
    const bool glyph =
        c >= 32 && !text_token_utils::IsLayoutToken(c) &&
        text_token_utils::PayloadWords(c) == 0;
    if (glyph ? !visitor.Glyph(c, advance(c))
              : !visitor.Token(scan, c, advance))
      break;
  }
  return false;
}

// Adds up a line as the pen draws it. A subclass may stop it at a glyph.
struct WidthVisitor {
  const uint32_t *buf;
  size_t length;
  int line_width;
  // Space the pen leaves after a picture, counted once something follows it.
  int picture_gap;
  bool in_line_picture;

  WidthVisitor(const uint32_t *buf, size_t length)
      : buf(buf), length(length), line_width(0), picture_gap(0),
        in_line_picture(false) {}

  bool Glyph(uint32_t, int advance) {
    line_width += picture_gap + advance;
    picture_gap = 0;
    return true;
  }

  bool Picture(int width, int space) {
    line_width += picture_gap + width;
    picture_gap = space;
    in_line_picture = true;
    return true;
  }

  template <class Advance>
  bool Token(size_t scan, uint32_t c, const Advance &advance) {
    switch (c) {
    case TEXT_UNDERLINE_ON:
    case TEXT_UNDERLINE_OFF:
    case TEXT_STRIKETHROUGH_ON:
    case TEXT_STRIKETHROUGH_OFF:
    case TEXT_OVERLINE_ON:
    case TEXT_OVERLINE_OFF:
    case TEXT_PRE_ON:
    case TEXT_PRE_OFF:
    case TEXT_IMAGE_LEADING_PARAGRAPH:
    case TEXT_IMAGE_FIGURE_WITH_CAPTION:
    case TEXT_IMAGE_CONTEXT_DEFAULT:
    case TEXT_LINK_END:
    case TEXT_SOFT_WRAP:
      return true;
    // The next paragraph's letters are not part of this line, even when the
    // '\n' between them was left out at the end of a screen.
    case TEXT_PARAGRAPH_LEFT:
    case TEXT_PARAGRAPH_CENTER:
    case TEXT_PARAGRAPH_RIGHT:
    case TEXT_PARAGRAPH_JUSTIFY:
    case TEXT_PARAGRAPH_LTR:
    case TEXT_PARAGRAPH_RTL:
    case TEXT_HR:
    case TEXT_HR_BOUNDS:
      return false;
    case TEXT_IMAGE_PLAN: {
      const int width = InlinePictureWidth(buf, length, scan);
      return width >= 0 && Picture(width, advance(' '));
    }
    case TEXT_IMAGE:
      if (!in_line_picture)
        return false;
      in_line_picture = false;
      return true;
    case TEXT_SCREEN_BREAK:
      // Text after the break is drawn on the other screen.
      return line_width == 0;
    default:
      // Other tokens draw nothing; a control character ends the line.
      return c >= 32 || text_token_utils::PayloadWords(c) > 0;
    }
  }
};

// Stops where the line no longer fits, at the last word that did.
struct VisualWidthVisitor : WidthVisitor {
  int available_width;
  int last_word_end_width;
  bool at_word_boundary;

  VisualWidthVisitor(const uint32_t *buf, size_t length, int available_width)
      : WidthVisitor(buf, length), available_width(available_width),
        last_word_end_width(0), at_word_boundary(true) {}

  bool Glyph(uint32_t c, int advance) {
    line_width += picture_gap;
    picture_gap = 0;
    // Trailing spaces are not counted, so centring ignores them.
    if (c == ' ' && !at_word_boundary)
      last_word_end_width = line_width;
    at_word_boundary = c == ' ';
    if (line_width + advance > available_width) {
      // With no word boundary yet, a hard break at what fits.
      if (c != ' ' && last_word_end_width > 0)
        line_width = last_word_end_width;
      return false;
    }
    line_width += advance;
    return true;
  }

  bool Picture(int width, int space) {
    if (line_width + picture_gap + width > available_width)
      return false;
    at_word_boundary = false;
    return WidthVisitor::Picture(width, space);
  }

  template <class Advance>
  bool Token(size_t scan, uint32_t c, const Advance &advance) {
    if (c != TEXT_IMAGE_PLAN)
      return WidthVisitor::Token(scan, c, advance);
    const int width = InlinePictureWidth(buf, length, scan);
    return width >= 0 && Picture(width, advance(' '));
  }
};

struct JustifyVisitor {
  JustifyLineScan scan;
  bool seen_glyph, soft_wrap, unsafe;
  int trailing_space, trailing_gaps;

  bool Glyph(uint32_t c, int advance) {
    soft_wrap = false;
    if (c == ' ') {
      if (seen_glyph) {
        trailing_space += advance;
        ++trailing_gaps;
      }
      return true;
    }
    scan.width += trailing_space + advance;
    scan.gaps += trailing_gaps;
    trailing_space = 0;
    trailing_gaps = 0;
    seen_glyph = true;
    return true;
  }

  template <class Advance>
  bool Token(size_t, uint32_t c, const Advance &) {
    switch (c) {
    case TEXT_UNDERLINE_ON:
    case TEXT_UNDERLINE_OFF:
    case TEXT_UNDERLINE_STYLE:
    case TEXT_STRIKETHROUGH_ON:
    case TEXT_STRIKETHROUGH_OFF:
    case TEXT_OVERLINE_ON:
    case TEXT_OVERLINE_OFF:
    case TEXT_COLOR:
    case TEXT_BG_COLOR:
    case TEXT_LINK_START:
    case TEXT_LINK_END:
    case TEXT_IMAGE_CONTEXT_DEFAULT:
      return true;
    case TEXT_SOFT_WRAP:
      soft_wrap = true;
      return true;
    default:
      // Anything else (picture, rule, preformatted text, pen changes, RTL,
      // paragraph markers) makes the line unsafe to stretch.
      unsafe = true;
      return false;
    }
  }
};

} // namespace

unsigned char ScriptPixelSize(unsigned char base) {
  const int size = (int)(base * 0.70f);
  return (unsigned char)(size > 6 ? size : 6);
}

int MeasureAlignedLineWidth(const uint32_t *buf, size_t length, size_t start,
                            bool bold, bool italic, bool mono,
                            MeasureGlyphFn measure, void *ctx, LineSize size) {
  if (!buf || !measure || start >= length)
    return 0;
  WidthVisitor line(buf, length);
  WalkLine(buf, length, start, bold, italic, mono, size, measure, ctx, line);
  return line.line_width;
}

int MeasureFirstVisualLineWidth(const uint32_t *buf, size_t length, size_t start,
                                bool bold, bool italic, bool mono,
                                int available_width,
                                MeasureGlyphFn measure, void *ctx, LineSize size) {
  if (!buf || !measure || start >= length || available_width <= 0)
    return 0;
  VisualWidthVisitor line(buf, length, available_width);
  WalkLine(buf, length, start, bold, italic, mono, size, measure, ctx, line);
  return line.line_width;
}

JustifyLineScan ScanJustifyLine(const uint32_t *buf, size_t length,
                                size_t start, bool bold, bool italic,
                                bool mono, MeasureGlyphFn measure, void *ctx,
                                LineSize size) {
  JustifyVisitor line = {{0, 0, false}, false, false, false, 0, 0};
  if (!buf || !measure || start >= length)
    return line.scan;
  const bool closed =
      WalkLine(buf, length, start, bold, italic, mono, size, measure, ctx, line);
  line.scan.justifiable = closed && !line.unsafe && line.soft_wrap &&
                          line.seen_glyph && line.scan.gaps > 0;
  return line.scan;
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
