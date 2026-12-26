#include "book/book_xml_text_emit.h"
#include "book/book.h"
#include "book/book_xml_inline_state.h"
#include "book/book_xml_justify_plan.h"

#include "shared/debug_log.h"
#include "shared/text_token_constants.h"
#include "shared/text_render_layout_utils.h"
#include "utf8proc.h"

#include <algorithm>
#include <cstring>
#include <string>

#ifndef SCREEN_ADVANCE_TRACE
#define SCREEN_ADVANCE_TRACE 0
#endif

#ifndef EPUB_LINE_TRACE
#define EPUB_LINE_TRACE 0
#endif

namespace {

// True when the paragraph being emitted is justified. Mirrors the marker the
// parser last emitted: the nearest enclosing block with an explicit alignment.
bool ActiveBlockIsJustified(const parsedata_t *p) {
  const book_xml_css_style_utils::TextAlign *align =
      book_xml_inline_state::ActiveBlockTextAlign(p);
  return align && *align == book_xml_css_style_utils::TextAlign::Justify;
}

// A layout wrap inside a justified paragraph: mark it so the renderer knows
// this line is not the last one. Emitted before the search annotation so the
// annotation stays attached to the '\n'.
void AppendSoftWrapMarker(parsedata_t *p) {
  if (ActiveBlockIsJustified(p))
    parse_append_page_byte(p, TEXT_SOFT_WRAP);
}

} // namespace

namespace book_xml_text_emit {

namespace {

static const int kTextWrapRightGuardPx = 2;

// Punctuation that stays with the word before it even past the right edge.
// Where p asks, only while it stays within the margin.
bool GluesPunctuation(const parsedata_t *p, bool linebegan, bool attached,
                      int end_x, int right_edge, int margin_right) {
  return linebegan && attached &&
         (!p || !p->keep_punctuation_inside ||
          end_x < right_edge + margin_right / 2);
}

// Width limits for the line being built. With per-screen metrics (landscape)
// they follow p->screen, because a screen advance changes the wrap width
// mid-fragment; otherwise the fragment-start width applies throughout.
struct LineLimits {
  int max_line_width;
  int right_edge;
};

LineLimits ResolveLineLimits(const parsedata_t *p,
                             const FlowEmitMetrics &metrics) {
  int width = metrics.display_width;
  if (metrics.per_screen_valid && p && p->screen >= 0 && p->screen < 2)
    width = metrics.screen_width_by_screen[p->screen];
  const int guard = (width > 32) ? kTextWrapRightGuardPx : 0;
  LineLimits limits;
  limits.max_line_width =
      std::max(1, width - metrics.margin_right - metrics.margin_left - guard);
  limits.right_edge = width - metrics.margin_right - guard;
  return limits;
}

bool IsClosingAttachedPunctuation(uint32_t cp) {
  switch (cp) {
    case '.': case ',': case ';': case ':': case '!': case '?':
    case ')': case ']': case '}':
    case 0x2019: // RIGHT SINGLE QUOTATION MARK '
    case 0x201D: // RIGHT DOUBLE QUOTATION MARK "
    case 0x00BB: // RIGHT-POINTING DOUBLE ANGLE QUOTATION MARK »
    case 0x203A: // SINGLE RIGHT-POINTING ANGLE QUOTATION MARK ›
    case 0x2026: // HORIZONTAL ELLIPSIS …
      return true;
    default:
      return false;
  }
}

bool SegmentIsOnlyClosingAttachedPunctuation(
    const std::vector<text_layout_utils::ShapedGlyph> &run, size_t start,
    size_t end) {
  if (start >= end || end > run.size())
    return false;
  for (size_t i = start; i < end; i++) {
    if (!IsClosingAttachedPunctuation(run[i].text.codepoint))
      return false;
  }
  return true;
}

bool IsHyphenationLetter(uint32_t cp) {
  if (cp == 0x00AD)
    return true; // book soft hyphen: part of the word, never a letter break
  switch (utf8proc_category((utf8proc_int32_t)cp)) {
  case UTF8PROC_CATEGORY_LU:
  case UTF8PROC_CATEGORY_LL:
  case UTF8PROC_CATEGORY_LT:
  case UTF8PROC_CATEGORY_LM:
  case UTF8PROC_CATEGORY_LO:
  case UTF8PROC_CATEGORY_MN:
    return true;
  default:
    return false;
  }
}

// Keep editorial soft hyphens and dictionary eligibility identical in both
// the greedy and paragraph-wide paths. The mask covers the letter core only.
size_t WordBreakMask(
    const std::vector<text_layout_utils::ShapedGlyph> &run, size_t start,
    size_t end, const FlowEmitMetrics &metrics,
    const hyphenation::Hyphenator *patterns, uint8_t *breaks, size_t *offset) {
  if (end <= start || end > run.size())
    return 0;
  size_t core_start = start, core_end = end;
  while (core_start < core_end &&
         !IsHyphenationLetter(run[core_start].text.codepoint))
    core_start++;
  while (core_end > core_start &&
         !IsHyphenationLetter(run[core_end - 1].text.codepoint))
    core_end--;
  const size_t n = core_end - core_start;
  if (n < (size_t)std::max(2, metrics.hyphen_min_word) ||
      n > hyphenation::Hyphenator::kMaxWordLength)
    return 0;
  uint32_t cps[hyphenation::Hyphenator::kMaxWordLength];
  *offset = core_start - start;
  bool has_shy = false;
  size_t letters = 0;
  for (size_t i = 0; i < n; i++) {
    const uint32_t cp = run[core_start + i].text.codepoint;
    if (!IsHyphenationLetter(cp))
      return 0; // digits, '/', '@', '.', '_' ...: numbers, URLs, code
    if (cp == 0x00AD)
      has_shy = true;
    else
      letters++;
    cps[i] = cp;
  }
  if (letters < (size_t)metrics.hyphen_min_word)
    return 0;
  if (has_shy) {
    for (size_t i = 0; i < n; i++)
      breaks[i] = (cps[i] == 0x00AD && i + 1 < n) ? 1 : 0;
  } else if (!patterns || !patterns->Hyphenate(cps, n, breaks)) {
    return 0;
  }
  return n;
}

} // namespace

size_t CollectHyphenationBreaks(
    const std::vector<text_layout_utils::ShapedGlyph> &run, size_t start,
    size_t end, const FlowEmitMetrics &metrics, uint8_t *breaks) {
  size_t offset = 0;
  const size_t n = WordBreakMask(run, start, end, metrics, metrics.hyphenator,
                                 breaks, &offset);
  if (!n)
    return 0;
  size_t count = 0;
  for (size_t i = n; i-- > 0;) {
    breaks[offset + i] = breaks[i];
    count += breaks[i] != 0;
  }
  std::fill(breaks, breaks + offset, 0);
  return count;
}

namespace {

// Picks where to split the word run[start, end) so that the prefix plus a
// hyphen still fits on the current line. Returns the exclusive end of the
// prefix (> start), or 0 when the word cannot or should not be hyphenated.
// `patterns` may be null: then only the book's own U+00AD break the word.
// Rules: word of >= hyphen_min_word letters, letters only (leading/trailing
// punctuation is ignored, digits/URL characters inside disable it), at most
// hyphen_max_streak hyphenated lines in a row, longest fitting prefix wins.
size_t FindHyphenationBreak(
    int pen_x, int streak,
    const std::vector<text_layout_utils::ShapedGlyph> &run,
    size_t start, size_t end, const FlowEmitMetrics &metrics,
    const LineLimits &limits, const hyphenation::Hyphenator *patterns,
    int *prefix_px) {
  if (metrics.hyphen_advance <= 0 || streak >= metrics.hyphen_max_streak)
    return 0;
  uint8_t breaks[hyphenation::Hyphenator::kMaxWordLength];
  size_t offset = 0;
  const size_t n = WordBreakMask(run, start, end, metrics, patterns, breaks,
                                 &offset);
  for (size_t i = n; i-- > 0;) {
    if (!breaks[i])
      continue;
    const size_t prefix_end = start + offset + i + 1;
    const int px =
        text_layout_utils::MeasureTextRun(run, start, prefix_end);
    if (pen_x + px + metrics.hyphen_advance < limits.right_edge) {
      *prefix_px = px;
      return prefix_end;
    }
  }
  return 0;
}

// Widow control: after `widow_break_after_lines` wrapped lines, move to the next
// screen so that it starts with at least two lines of the paragraph.
void ForceWidowBreakIfDue(parsedata_t *p, const FlowEmitMetrics &metrics,
                          int *lines_done) {
  if (metrics.widow_break_after_lines <= 0 || !metrics.force_advance_screen)
    return;
  if (++*lines_done != metrics.widow_break_after_lines)
    return;
  metrics.force_advance_screen(p, metrics.force_advance_ctx);
  p->pen.x = std::max(metrics.base_margin_left, metrics.margin_left);
}

void AdvancePageIfNeeded(parsedata_t *p, int lineheight,
                         AdvancePageOnOverflowFn advance_page_on_overflow,
                         void *advance_ctx) {
  if (advance_page_on_overflow)
    advance_page_on_overflow(p, lineheight, advance_ctx);
}

void AlignFreshLineToEffectiveLeftMargin(parsedata_t *p,
                                         const FlowEmitMetrics &metrics) {
  if (!p || p->linebegan)
    return;

  p->pen.x = std::max(metrics.base_margin_left, metrics.margin_left);
}

void EmitFreshLineStartX(parsedata_t *p, const FlowEmitMetrics &metrics) {
  if (!p || p->linebegan || p->pen.x == metrics.base_margin_left)
    return;
#if defined(DSLIBRIS_DEBUG) && SCREEN_ADVANCE_TRACE
  DBG_LOGF_CAT(p->reporter, DBG_LEVEL_DEBUG, DBG_CAT_LAYOUT,
               "EmitFreshLineStartX: pen.x=%d base=%d buflen=%d screen=%d",
               p->pen.x, metrics.base_margin_left, (int)p->buflen, p->screen);
#endif
  parse_append_page_byte(p, TEXT_LINE_START_X);
  parse_append_page_byte(p, (u32)p->pen.x);
}

bool CurrentLineFitsEmitMetrics(const parsedata_t *p, int pen_y,
                                const FlowEmitMetrics &metrics) {
  int max_height = metrics.screen_max_height;
  int bottom_margin = metrics.screen_bottom_margin;
  if (metrics.per_screen_valid && p && p->screen >= 0 && p->screen < 2) {
    max_height = metrics.screen_max_height_by_screen[p->screen];
    bottom_margin = metrics.screen_bottom_margin_by_screen[p->screen];
  }
  if (max_height > 0 && bottom_margin >= 0) {
    return text_render_layout_utils::CurrentLineFitsScreen(
        pen_y, metrics.lineheight, metrics.linespacing, max_height,
        bottom_margin);
  }
  return (metrics.overflow_threshold <= 0) ||
         (pen_y <= metrics.overflow_threshold);
}

#if defined(DSLIBRIS_DEBUG) && EPUB_LINE_TRACE
std::string DebugSegmentText(const char *txt, size_t start, size_t end) {
  std::string out;
  if (!txt || end <= start)
    return out;
  const size_t max_len = 64;
  for (size_t i = start; i < end && out.size() < max_len; i++) {
    const unsigned char c = (unsigned char)txt[i];
    if (c == '\n')
      out += "\\n";
    else if (c == '\r')
      out += "\\r";
    else if (c == '\t')
      out += "\\t";
    else if (c >= 32 && c < 127)
      out.push_back((char)c);
    else if (c >= 128)
      out.push_back('?');
  }
  return out;
}

void TraceParserLineEvent(parsedata_t *p, const FlowEmitMetrics &metrics,
                          const char *event, int y_before, int x_before,
                          const char *text) {
  if (!p)
    return;
  DBG_LOGF_CAT(
      p->reporter, DBG_LEVEL_DEBUG, DBG_CAT_EPUB,
      "LINETRACE parse %s scr=%d y=%d x=%d pen=(%d,%d) lh=%d ls=%d maxH=%d botM=%d threshold=%d fits=%d lb=%d p_content=%d text=\"%s\"",
      event ? event : "?", p->screen, y_before, x_before, p->pen.x, p->pen.y,
      metrics.lineheight, metrics.linespacing, metrics.screen_max_height,
      metrics.screen_bottom_margin, metrics.overflow_threshold,
      CurrentLineFitsEmitMetrics(p, y_before, metrics) ? 1 : 0,
      p->linebegan ? 1 : 0, p->paragraph_has_content ? 1 : 0,
      text ? text : "");
}
#endif

} // namespace

// Length of the buffer ignoring trailing TEXT_COLOR / TEXT_BG_COLOR /
// TEXT_FONT_SIZE pairs, which are written at style boundaries and may follow a
// space or newline. A pixel size of 9, 10 or 32 equals '\t', '\n' or ' ', so
// the argument must never be read as content.
static int ContentLenSkippingColorTokens(const parsedata_t *p) {
  int len = (int)p->buflen;
  while (len >= 2 && (p->buf[len - 2] == TEXT_COLOR ||
                      p->buf[len - 2] == TEXT_BG_COLOR ||
                      p->buf[len - 2] == TEXT_FONT_SIZE))
    len -= 2;
  return len;
}

bool ParsedBufferEndsWithWhitespace(const parsedata_t *p) {
  if (!p || p->buflen == 0)
    return false;
  const int len = ContentLenSkippingColorTokens(p);
  if (len == 0)
    return false;
  const u32 c = p->buf[len - 1];
  return c == ' ' || c == '\n' || c == '\t';
}

static uint32_t ApplyTextTransform(uint32_t cp, u8 transform,
                                   bool *word_start) {
  if (transform == 1) {
    return (uint32_t)utf8proc_toupper((utf8proc_int32_t)cp);
  } else if (transform == 2) {
    return (uint32_t)utf8proc_tolower((utf8proc_int32_t)cp);
  } else if (transform == 3 && word_start) {
    const bool was_start = *word_start;
    *word_start = (cp == ' ' || cp == '\t' || cp == '\n');
    if (was_start)
      return (uint32_t)utf8proc_toupper((utf8proc_int32_t)cp);
  }
  return cp;
}

static void AppendUtf8Codepoint(std::string *out, uint32_t cp) {
  if (!out)
    return;
  utf8proc_uint8_t encoded[4];
  const utf8proc_ssize_t len =
      utf8proc_encode_char((utf8proc_int32_t)cp, encoded);
  if (len <= 0)
    return;
  out->append((const char *)encoded, (size_t)len);
}

std::string TransformUtf8ForLayout(parsedata_t *p, const char *utf8,
                                   size_t utf8_len) {
  if (!utf8 || utf8_len == 0)
    return std::string();

  const u8 transform = parse_resolve_text_transform(p);
  if (!transform)
    return std::string(utf8, utf8_len);

  std::string out;
  out.reserve(utf8_len);
  size_t offset = 0;
  while (offset < utf8_len) {
    uint32_t cp = 0;
    size_t consumed = text_unicode_utils::DecodeNextDisplayCodepoint(
        utf8 + offset, utf8_len - offset, &cp);
    if (consumed == 0) {
      offset++;
      continue;
    }
    cp = ApplyTextTransform(cp, transform,
                            p ? &p->text_transform_word_start : NULL);
    AppendUtf8Codepoint(&out, cp);
    offset += consumed;
  }
  return out;
}

void EmitLineRightMargin(parsedata_t *p) {
  if (p->linebegan || p->block_margin_right <= 0)
    return;
  parse_append_page_byte(p, TEXT_LINE_RIGHT_MARGIN);
  parse_append_page_byte(p, (u32)p->block_margin_right);
}

static void AppendParsedCodepointsImpl(parsedata_t *p, const char *utf8,
                                       size_t utf8_len,
                                       bool apply_text_transform) {
  EmitLineRightMargin(p);
  const u8 transform =
      apply_text_transform ? parse_resolve_text_transform(p) : 0;
  size_t offset = 0;
  while (offset < utf8_len) {
    uint32_t cp = 0;
    size_t consumed = text_unicode_utils::DecodeNextDisplayCodepoint(
        utf8 + offset, utf8_len - offset, &cp);
    if (consumed == 0) {
      offset++;
      continue;
    }
    if (transform)
      cp = ApplyTextTransform(cp, transform, &p->text_transform_word_start);
    parse_append_page_byte(p, (u32)cp);
    offset += consumed;
  }
}

void AppendParsedCodepoints(parsedata_t *p, const char *utf8, size_t utf8_len) {
  AppendParsedCodepointsImpl(p, utf8, utf8_len, true);
}

void AppendParsedCodepointsRaw(parsedata_t *p, const char *utf8,
                               size_t utf8_len) {
  AppendParsedCodepointsImpl(p, utf8, utf8_len, false);
}

static void AppendShapedCodepoints(
    parsedata_t *p, const std::vector<text_layout_utils::ShapedGlyph> &run,
    size_t start, size_t end, bool apply_text_transform) {
  EmitLineRightMargin(p);
  const u8 transform =
      apply_text_transform ? parse_resolve_text_transform(p) : 0;
  for (size_t i = start; i < end; ++i) {
    uint32_t cp = run[i].text.codepoint;
    if (transform)
      cp = ApplyTextTransform(cp, transform, &p->text_transform_word_start);
    parse_append_page_byte(p, (u32)cp);
  }
}

void EmitBidiSegment(parsedata_t *p,
                     const std::vector<text_layout_utils::ShapedGlyph> &run,
                     size_t seg_start, size_t seg_end,
                     const std::vector<text_bidi_utils::BidiRun> &runs,
                     bool apply_text_transform) {
  if (seg_start >= seg_end)
    return;
  std::vector<uint32_t> cps;
  cps.reserve(seg_end - seg_start);
  for (size_t i = seg_start; i < seg_end; i++)
    cps.push_back(run[i].text.codepoint);

  std::vector<text_bidi_utils::BidiRun> local_runs;
  local_runs.reserve(runs.size());
  for (size_t r = 0; r < runs.size(); r++) {
    const text_bidi_utils::BidiRun &br = runs[r];
    const size_t run_start = br.start;
    const size_t run_end = br.start + br.length;
    const size_t i_start = (run_start < seg_start) ? seg_start : run_start;
    const size_t i_end = (run_end > seg_end) ? seg_end : run_end;
    if (i_start >= i_end)
      continue;

    text_bidi_utils::BidiRun local;
    local.start = i_start - seg_start;
    local.length = i_end - i_start;
    local.bidi_level = br.bidi_level;
    local_runs.push_back(local);
  }

  text_bidi_utils::ReorderLineForDisplay(cps, 0, cps.size(), local_runs);
  EmitLineRightMargin(p);
  const u8 transform =
      apply_text_transform ? parse_resolve_text_transform(p) : 0;
  const uint32_t search_begin = p->buflen;
  for (size_t i = 0; i < cps.size(); i++) {
    uint32_t cp = cps[i];
    if (transform)
      cp = ApplyTextTransform(cp, transform, &p->text_transform_word_start);
    parse_append_page_byte(p, (u32)cp);
  }
  if ((uint32_t)p->buflen > search_begin) {
    page_search::Annotate(p->search_events, search_begin, page_search::RtlStart);
    page_search::Annotate(p->search_events, p->buflen, page_search::RtlEnd);
  }
}

bool DetectParagraphRTL(
    const std::vector<text_layout_utils::ShapedGlyph> &run) {
  for (size_t i = 0; i < run.size(); i++) {
    uint32_t cp = run[i].text.codepoint;
    if ((cp >= 0x0041 && cp <= 0x005A) || (cp >= 0x0061 && cp <= 0x007A) ||
        (cp >= 0x00C0 && cp <= 0x024F))
      return false;
    if ((cp >= 0x0590 && cp <= 0x05FF) || (cp >= 0x0600 && cp <= 0x06FF) ||
        (cp >= 0x08A0 && cp <= 0x08FF) || (cp >= 0xFB50 && cp <= 0xFDFF) ||
        (cp >= 0xFE70 && cp <= 0xFEFF))
      return true;
  }
  return false;
}

int CountFlowedLines(const parsedata_t *p,
                     const std::vector<text_layout_utils::ShapedGlyph> &run,
                     const FlowEmitMetrics &metrics, int slots) {
  if (!p || run.empty() || slots < 2 || p->linebegan)
    return 0;
  // Per-screen widths differ in landscape: the simulation would be inexact.
  if (metrics.per_screen_valid &&
      metrics.screen_width_by_screen[0] != metrics.screen_width_by_screen[1])
    return 0;
  const LineLimits limits = ResolveLineLimits(p, metrics);
  // Cheap gate: n >= ceil(width / line) and rarely exceeds 1.5x that. Only a
  // fragment that can land exactly one line past `slots` needs the simulation.
  const int total_px =
      text_layout_utils::MeasureTextRun(run, 0, run.size());
  const int min_lines = (total_px + limits.max_line_width - 1) /
                        limits.max_line_width;
  if (min_lines > slots + 1 || (min_lines * 3) / 2 + 1 < slots + 1)
    return 0;

  const hyphenation::Hyphenator *patterns =
      ActiveBlockIsJustified(p) ? metrics.hyphenator : NULL;
  int x = std::max(metrics.base_margin_left, metrics.margin_left);
  if (metrics.text_indent_px > 0)
    x += std::min(metrics.text_indent_px,
                  std::max(0, limits.right_edge - x - 1));
  int lines = 1;
  int streak = p->hyphen_streak;
  bool linebegan = false;
  bool space_pending = false;
  size_t i = 0;
  while (i < run.size() && lines <= slots + 1) {
    const text_layout_utils::ShapedGlyph &unit = run[i];
    if (unit.text.codepoint == '\r') {
      i++;
      continue;
    }
    if (unit.text.whitespace) {
      if (unit.text.breakable_space) {
        if (linebegan && !space_pending) {
          x += metrics.spaceadvance;
          space_pending = true;
        }
      } else {
        if (x + unit.advance >= limits.right_edge) {
          lines++;
          x = metrics.margin_left;
        }
        x += unit.advance;
        linebegan = true;
        space_pending = false;
      }
      i++;
      continue;
    }
    text_layout_utils::LineBreakMeasureResult seg =
        text_layout_utils::FindLineBreakAndMeasure(run, i,
                                                   limits.max_line_width);
    size_t end = seg.end_index > i ? seg.end_index : i + 1;
    const bool attached =
        SegmentIsOnlyClosingAttachedPunctuation(run, i, end);
    const bool need_wrap =
        (x + seg.width >= limits.right_edge) &&
        !GluesPunctuation(p, linebegan, attached, x + seg.width,
                          limits.right_edge, metrics.margin_right);
    if (need_wrap && linebegan && metrics.hyphen_advance > 0) {
      int prefix_px = 0;
      const size_t prefix_end = FindHyphenationBreak(
          x, streak, run, i, end, metrics, limits, patterns, &prefix_px);
      if (prefix_end > i && seg.width <= limits.max_line_width) {
        lines++;
        streak++;
        x = metrics.margin_left;
        linebegan = false;
        space_pending = false;
        i = prefix_end;
        continue;
      }
    }
    if (need_wrap) {
      lines++;
      streak = 0;
      x = metrics.margin_left;
    }
    x += seg.width;
    linebegan = true;
    space_pending = false;
    i = end;
  }
  return lines;
}

static bool BookLanguageIsRtl(const parsedata_t *p) {
  if (!p || !p->book)
    return false;
  const std::string &lang = p->book->GetLanguage();
  if (lang.size() < 2 || (lang.size() > 2 && lang[2] != '-' && lang[2] != '_'))
    return false;
  static const char *const kRtl[] = {"ar", "he", "iw", "fa", "ur", "yi"};
  const char code[3] = {(char)(lang[0] | 0x20), (char)(lang[1] | 0x20), 0};
  for (size_t i = 0; i < sizeof(kRtl) / sizeof(kRtl[0]); ++i)
    if (!strcmp(code, kRtl[i]))
      return true;
  return false;
}

void EmitFlowedShapedText(
    parsedata_t *p, const char *txt,
    const std::vector<text_layout_utils::ShapedGlyph> &run, bool has_rtl,
    const std::vector<text_bidi_utils::BidiRun> &bidi_runs,
    const FlowEmitMetrics &metrics,
    AdvancePageOnOverflowFn advance_page_on_overflow, void *advance_ctx) {
  if (!p || !txt)
    return;

  // A left-to-right paragraph that only quotes an RTL word stays on the left.
  // Books in an RTL language keep their paragraphs on the right even when one
  // starts with a Latin word.
  const bool rtl_paragraph =
      has_rtl && (DetectParagraphRTL(run) || BookLanguageIsRtl(p));
  if (has_rtl)
    parse_append_page_byte(p, rtl_paragraph ? TEXT_PARAGRAPH_RTL
                                            : TEXT_PARAGRAPH_LTR);

  LineLimits limits = ResolveLineLimits(p, metrics);
  // Plans preserve the greedy line count, so the existing widow simulation
  // and its forced screen break remain valid.
  JustifyPlan plan;
  if (!has_rtl && p->in_paragraph && p->paragraph_text_complete &&
      !p->paragraph_has_content && !p->linebegan && metrics.hyphen_advance > 0 &&
      (!metrics.per_screen_valid ||
       metrics.screen_width_by_screen[0] == metrics.screen_width_by_screen[1]) &&
      ActiveBlockIsJustified(p))
    BuildJustifyPlan(run, metrics, limits.right_edge, &plan);
  size_t next_line = 0;
  size_t unit_index = 0;
  if (!p->linebegan)
    p->hyphen_streak = 0; // fresh line: a new paragraph or after a break
  int lines_done = 0;     // layout wraps so far (widow control)
  AlignFreshLineToEffectiveLeftMargin(p, metrics);
  if (metrics.text_indent_px > 0 && !p->linebegan) {
    const int indent_limit = limits.right_edge - p->pen.x - 1;
    p->pen.x += std::min(metrics.text_indent_px, std::max(0, indent_limit));
  }

  while (unit_index < run.size()) {
    limits = ResolveLineLimits(p, metrics);
    const text_layout_utils::ShapedGlyph &unit = run[unit_index];
    if (unit.text.codepoint == '\r') {
      unit_index++;
      continue;
    }
    if (has_rtl) {
      if (rtl_paragraph && p->linebegan && p->pen.x > metrics.margin_left) {
        // Save pre-wrap pen.y: overflow check must use it (matches renderer).
        const int pen_y_before = p->pen.y;
        parse_append_page_byte(p, '\n');
        p->pen.x = metrics.margin_left;
        p->linebegan = false;
        AdvancePageIfNeeded(p, metrics.lineheight, advance_page_on_overflow,
                            advance_ctx);
        // Advance pen.y only if no screen advance occurred.
        if (p->pen.y == pen_y_before)
          p->pen.y += (metrics.lineheight + metrics.linespacing);
      }

      if (p->in_paragraph)
        p->paragraph_has_content = true;

      const size_t space_begin = unit_index;
      while (unit_index < run.size() && run[unit_index].text.whitespace &&
             run[unit_index].text.breakable_space) {
        unit_index++;
      }
      // Left-to-right text continues the line that is already open.
      if (!rtl_paragraph && unit_index > space_begin && p->linebegan &&
          !ParsedBufferEndsWithWhitespace(p)) {
        parse_append_page_byte(p, ' ');
        p->pen.x += metrics.spaceadvance;
      }
      if (unit_index >= run.size() || run[unit_index].text.codepoint == '\n')
        continue;

      // Advance before measuring: the scan below has no token side effects,
      // and the line must be measured against the screen it will land on
      // (per-screen wrap widths differ in landscape).
      AdvancePageIfNeeded(p, metrics.lineheight, advance_page_on_overflow,
                          advance_ctx);
      limits = ResolveLineLimits(p, metrics);

      const size_t line_start = unit_index;
      size_t line_end = unit_index;
      int line_px = 0;
      size_t scan = unit_index;
      const int line_room =
          rtl_paragraph
              ? limits.max_line_width
              : std::max(1, std::min(limits.max_line_width,
                                     limits.right_edge - (int)p->pen.x));

      while (scan < run.size()) {
        const uint32_t scp = run[scan].text.codepoint;
        if (scp == '\r') {
          scan++;
          continue;
        }
        if (scp == '\n')
          break;

        size_t space_start = scan;
        while (scan < run.size() && run[scan].text.whitespace &&
               run[scan].text.breakable_space) {
          scan++;
        }
        if (scan >= run.size() || run[scan].text.codepoint == '\n')
          break;

        text_layout_utils::LineBreakMeasureResult word =
            text_layout_utils::FindLineBreakAndMeasure(run, scan,
                                                       limits.max_line_width);
        size_t word_end = word.end_index > scan ? word.end_index : scan + 1;
        int word_px =
            (int)text_layout_utils::MeasureTextRun(run, scan, word_end);
        int space_px = (line_px > 0)
                           ? (int)text_layout_utils::MeasureTextRun(run,
                                                                    space_start,
                                                                    scan)
                           : 0;
        if (line_px > 0 && line_px + space_px + word_px > line_room)
          break;
        // Not even the first word fits after the text already on this line.
        if (line_px == 0 && !rtl_paragraph && p->linebegan &&
            word_px > line_room)
          break;

        line_px += space_px + word_px;
        scan = word_end;
        line_end = scan;
      }

      while (line_end > line_start && run[line_end - 1].text.whitespace &&
             run[line_end - 1].text.breakable_space) {
        line_end--;
      }
      if (line_end <= line_start && !rtl_paragraph && p->linebegan) {
        const int pen_y_before = p->pen.y;
        parse_append_page_byte(p, '\n');
        p->pen.x = metrics.margin_left;
        p->linebegan = false;
        AdvancePageIfNeeded(p, metrics.lineheight, advance_page_on_overflow,
                            advance_ctx);
        if (p->pen.y == pen_y_before)
          p->pen.y += (metrics.lineheight + metrics.linespacing);
        continue;
      }
      if (line_end <= line_start)
        line_end = line_start + 1;

      if (rtl_paragraph) {
        parse_append_page_byte(p, TEXT_RTL_LINE_PX);
        parse_append_page_byte(p, (u32)line_px);
      } else {
        AlignFreshLineToEffectiveLeftMargin(p, metrics);
        EmitFreshLineStartX(p, metrics);
      }
      EmitBidiSegment(p, run, line_start, line_end, bidi_runs,
                      !metrics.text_already_transformed);
      p->linebegan = true;
      p->current_screen_has_drawable_content = true;
      p->pen.x = (rtl_paragraph ? metrics.margin_left : (int)p->pen.x) +
                 (u16)line_px;

      unit_index = line_end;
      while (unit_index < run.size() && run[unit_index].text.whitespace &&
             run[unit_index].text.breakable_space) {
        unit_index++;
      }
      if (!rtl_paragraph && unit_index > line_end && unit_index >= run.size()) {
        // Keep the space before whatever inline text follows.
        parse_append_page_byte(p, ' ');
        p->pen.x += metrics.spaceadvance;
      }

      if (unit_index < run.size() && run[unit_index].text.codepoint != '\n') {
        const int pen_y_before = p->pen.y;
        parse_append_page_byte(p, '\n');
        p->pen.x = metrics.margin_left;
        p->linebegan = false;
        AdvancePageIfNeeded(p, metrics.lineheight, advance_page_on_overflow,
                            advance_ctx);
        if (p->pen.y == pen_y_before)
          p->pen.y += (metrics.lineheight + metrics.linespacing);
      }
      continue;
    }

    if (unit.text.whitespace) {
      if (unit.text.breakable_space && !p->linebegan)
        page_search::Annotate(p->search_events, p->buflen, page_search::Space);
      if (unit.text.breakable_space && p->linebegan &&
          !ParsedBufferEndsWithWhitespace(p)) {
        parse_append_page_byte(p, ' ');
        p->pen.x += metrics.spaceadvance;
      } else if (!unit.text.breakable_space) {
        u16 unit_advance = (u16)unit.advance;
        if ((p->pen.x + unit_advance) >= limits.right_edge) {
          AppendSoftWrapMarker(p);
          parse_append_page_byte(p, '\n');
          p->pen.x = metrics.margin_left;
          p->pen.y += (metrics.lineheight + metrics.linespacing);
          p->linebegan = false;
        }
        AdvancePageIfNeeded(p, metrics.lineheight, advance_page_on_overflow,
                            advance_ctx);
        AlignFreshLineToEffectiveLeftMargin(p, metrics);
        EmitFreshLineStartX(p, metrics);
        AppendShapedCodepoints(p, run, unit_index, unit_index + 1,
                               !metrics.text_already_transformed);
        p->pen.x += unit_advance;
        p->linebegan = true;
        p->current_screen_has_drawable_content = true;
      }
      unit_index++;
      continue;
    }

    if (p->in_paragraph)
      p->paragraph_has_content = true;

    text_layout_utils::LineBreakMeasureResult segment =
        text_layout_utils::FindLineBreakAndMeasure(run, unit_index,
                                                   limits.max_line_width);
    size_t segment_end_index = segment.end_index;
    if (segment_end_index <= unit_index)
      segment_end_index = unit_index + 1;
    u16 advance = (u16)segment.width;

    const bool attached_closing_punctuation =
        SegmentIsOnlyClosingAttachedPunctuation(run, unit_index,
                                                segment_end_index);
    // Punctuation glue: if a trailing space was already emitted into the
    // buffer just before this closing-punctuation segment (e.g. from a
    // collapsed newline at an inline style boundary), remove it so the
    // punctuation appears adjacent to the previous word.
    const int glue_len = p->buflen > 0 ? ContentLenSkippingColorTokens(p) : 0;
    if (attached_closing_punctuation && p->linebegan && glue_len > 0 &&
        p->buf[glue_len - 1] == (u32)' ') {
      // Drop the space word but keep any colour tokens that follow it.
      for (int i = glue_len - 1; i + 1 < (int)p->buflen; ++i)
        p->buf[i] = p->buf[i + 1];
      p->buflen--;
      p->pen.x = (p->pen.x > (int)metrics.spaceadvance)
                     ? (p->pen.x - metrics.spaceadvance)
                     : metrics.margin_left;
    }
    const size_t planned =
        next_line < plan.count ? plan.breaks[next_line] : run.size();
    const bool split_word = planned > unit_index && planned < segment_end_index;
    const bool break_before = planned == unit_index;
    if (break_before || split_word)
      ++next_line;
    const bool need_wrap = break_before || split_word ||
        ((p->pen.x + advance) >= limits.right_edge &&
         !GluesPunctuation(p, p->linebegan, attached_closing_punctuation,
                           p->pen.x + advance, limits.right_edge,
                           metrics.margin_right));
#if defined(DSLIBRIS_DEBUG) && EPUB_LINE_TRACE
    const std::string segment_text = DebugSegmentText(
        txt, unit.text.byte_offset,
        run[segment_end_index - 1].text.byte_offset +
            run[segment_end_index - 1].text.byte_length);
    const int segment_y_before = p->pen.y;
    const int segment_x_before = p->pen.x;
#endif
    if (need_wrap && !break_before && p->linebegan &&
        metrics.hyphen_advance > 0) {
      // Planned cuts may deliberately use an earlier legal prefix.
      int prefix_px = 0;
      size_t prefix_end = planned;
      if (split_word)
        prefix_px = text_layout_utils::MeasureTextRun(run, unit_index, planned);
      else
        prefix_end = FindHyphenationBreak(
            p->pen.x, p->hyphen_streak, run, unit_index, segment_end_index,
            metrics, limits, ActiveBlockIsJustified(p) ? metrics.hyphenator : NULL,
            &prefix_px);
      if (prefix_end > unit_index && segment.width <= limits.max_line_width) {
        AppendShapedCodepoints(p, run, unit_index, prefix_end,
                               !metrics.text_already_transformed);
        // The hyphen is a real '-' token (same advance that was used to pick
        // the break); search skips it like the layout newline below.
        page_search::Annotate(p->search_events, p->buflen, page_search::Skip);
        parse_append_page_byte(p, '-');
        p->pen.x += prefix_px + metrics.hyphen_advance;
        p->current_screen_has_drawable_content = true;
        p->hyphen_streak++;
        AppendSoftWrapMarker(p);
        page_search::Annotate(p->search_events, p->buflen, page_search::Skip);
        parse_append_page_byte(p, '\n');
        p->pen.x = metrics.margin_left;
        p->pen.y += (metrics.lineheight + metrics.linespacing);
        p->linebegan = false;
        unit_index = prefix_end;
        ForceWidowBreakIfDue(p, metrics, &lines_done);
        continue;
      }
    }
    if (need_wrap) {
      p->hyphen_streak = 0;
      AppendSoftWrapMarker(p);
      // A layout newline inside a word is not a searchable space.
      if (unit_index == 0 || !run[unit_index - 1].text.whitespace)
        page_search::Annotate(p->search_events, p->buflen, page_search::Skip);
#if defined(DSLIBRIS_DEBUG) && EPUB_LINE_TRACE
      TraceParserLineEvent(p, metrics, "wrap-width-before", p->pen.y,
                           p->pen.x, segment_text.c_str());
#endif
      parse_append_page_byte(p, '\n');
      p->pen.x = metrics.margin_left;
      p->pen.y += (metrics.lineheight + metrics.linespacing);
      p->linebegan = false;
      ForceWidowBreakIfDue(p, metrics, &lines_done);
#if defined(DSLIBRIS_DEBUG) && EPUB_LINE_TRACE
      TraceParserLineEvent(p, metrics, "wrap-width-after", p->pen.y,
                           p->pen.x, segment_text.c_str());
#endif
    }
    // Advance to the next screen/page only if the candidate line (p->pen.y
    // after any wrap) itself cannot be drawn. A candidate line may be valid
    // even when there is no room for a following line.
    {
      if (!CurrentLineFitsEmitMetrics(p, p->pen.y, metrics)) {
#if defined(DSLIBRIS_DEBUG) && EPUB_LINE_TRACE
        TraceParserLineEvent(p, metrics, "overflow-before-advance", p->pen.y,
                             p->pen.x, segment_text.c_str());
#endif
        const int screen_before_advance = p->screen;
        AdvancePageIfNeeded(p, metrics.lineheight, advance_page_on_overflow,
                            advance_ctx);
#if defined(DSLIBRIS_DEBUG) && EPUB_LINE_TRACE
        TraceParserLineEvent(p, metrics, "overflow-after-advance", p->pen.y,
                             p->pen.x, segment_text.c_str());
#endif
#if defined(DSLIBRIS_DEBUG) && SCREEN_ADVANCE_TRACE
        if (p->screen != screen_before_advance ||
            (screen_before_advance == 1 && p->screen == 0)) {
          DBG_LOGF_CAT(p->reporter, DBG_LEVEL_DEBUG, DBG_CAT_LAYOUT,
                       "ScreenAdv in EmitFlowedShapedText: scr %d->%d "
                       "pen.x=%d base=%d linebegan=%d buflen=%d",
                       screen_before_advance, p->screen, p->pen.x,
                       metrics.base_margin_left, p->linebegan ? 1 : 0,
                       (int)p->buflen);
        }
#endif
        AlignFreshLineToEffectiveLeftMargin(p, metrics);
        // The segment was measured against the previous screen's wrap width;
        // remeasure when the advance landed on a screen with a different one.
        if (metrics.per_screen_valid && p->screen != screen_before_advance) {
          const LineLimits new_limits = ResolveLineLimits(p, metrics);
          if (new_limits.max_line_width != limits.max_line_width) {
            limits = new_limits;
            segment = text_layout_utils::FindLineBreakAndMeasure(
                run, unit_index, limits.max_line_width);
            segment_end_index = segment.end_index;
            if (segment_end_index <= unit_index)
              segment_end_index = unit_index + 1;
            advance = (u16)segment.width;
          }
        }
      }
    }
    EmitFreshLineStartX(p, metrics);
    if (has_rtl)
      EmitBidiSegment(p, run, unit_index, segment_end_index, bidi_runs,
                      !metrics.text_already_transformed);
    else
      AppendShapedCodepoints(p, run, unit_index, segment_end_index,
                             !metrics.text_already_transformed);
    p->linebegan = true;
    p->current_screen_has_drawable_content = true;
    p->pen.x += advance;
#if defined(DSLIBRIS_DEBUG) && EPUB_LINE_TRACE
    TraceParserLineEvent(p, metrics, "emit-segment", segment_y_before,
                         segment_x_before, segment_text.c_str());
#endif
    unit_index = segment_end_index;
  }
}

} // namespace book_xml_text_emit
