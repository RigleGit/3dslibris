#include "book/book_xml_justify_plan.h"

#include "book/book_xml_text_emit.h"
#include "utf8proc.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <new>

namespace book_xml_text_emit {
namespace {

const size_t kMaxWords = JustifyPlan::kMaxWords;
const size_t kMaxPoints = 384;
const size_t kMaxGlyphs = 4096;
const size_t kMaxTransitions = 8192;
const size_t kMaxTraceEntries = 4200;
const uint64_t kUnreachable = std::numeric_limits<uint64_t>::max();

enum BreakKind : uint8_t { WordBoundary, PatternBreak, SoftHyphen };

struct Point {
  int end_px;
  int start_px;
  uint16_t index;
  uint8_t word;
  BreakKind kind;
};

struct State {
  uint64_t score;
  uint16_t parent;
  uint8_t singles;
  uint8_t hyphens;
};

struct TraceEntry {
  uint16_t parent;
  uint16_t point;
};

struct Splits {
  uint16_t begin;
  uint16_t end;
};

struct Workspace {
  // Word boundaries occupy [1, words]. Discretionary points are appended
  // on demand, so a word's dictionary lookup is shared by all candidate lines.
  Splits splits[kMaxWords + 1];
  size_t words;
  Point points[kMaxPoints];
  State layers[2][kMaxPoints * 2];
  TraceEntry trace[kMaxTraceEntries];
  size_t point_count;
};

static_assert(sizeof(Workspace) + sizeof(JustifyPlan) + 1024 <= 48 * 1024,
              "Justification planning must stay within its memory budget");

bool HasWordCharacter(uint32_t cp) {
  const utf8proc_category_t category =
      utf8proc_category(static_cast<utf8proc_int32_t>(cp));
  return (category >= UTF8PROC_CATEGORY_LU && category <= UTF8PROC_CATEGORY_LO) ||
         (category >= UTF8PROC_CATEGORY_ND && category <= UTF8PROC_CATEGORY_NO);
}

bool CollectPoints(const std::vector<text_layout_utils::ShapedGlyph> &run,
                   const FlowEmitMetrics &metrics, int line_width,
                   Workspace *work) {
  for (size_t i = 0; i < run.size(); ++i) {
    const auto &glyph = run[i];
    const uint32_t cp = glyph.text.codepoint;
    if (glyph.bidi_level != 0 || glyph.advance < 0 ||
        glyph.advance >= line_width || cp < ' ' || cp == 0x7F ||
        cp == 0x2060 || cp >= 0x110000 ||
        (glyph.text.must_break_after && i + 1 != run.size()) ||
        (glyph.text.whitespace &&
         (!glyph.text.breakable_space || cp != ' ')))
      return false;
  }

  size_t i = 0;
  while (i < run.size() && run[i].text.whitespace)
    ++i;
  work->points[0] = {0, 0, static_cast<uint16_t>(i), 0, WordBoundary};
  work->point_count = 1;
  int px = 0;
  for (size_t word = 0; i < run.size(); ++word) {
    if (word == kMaxWords)
      return false;
    const size_t start = i;
    const int start_px = px;
    bool has_word_character = false;
    bool has_soft_hyphen = false;
    while (i < run.size() && !run[i].text.whitespace) {
      const auto &glyph = run[i];
      if (glyph.text.allow_break_after && glyph.text.codepoint != 0x00AD &&
          i + 1 < run.size() && !run[i + 1].text.whitespace)
        return false;
      has_soft_hyphen |= glyph.text.codepoint == 0x00AD;
      px += glyph.advance;
      has_word_character = has_word_character ||
                           HasWordCharacter(glyph.text.codepoint);
      ++i;
    }
    const size_t end = i;
    if (!has_word_character || px - start_px <= 0 ||
        px - start_px >= line_width ||
        end - start > hyphenation::Hyphenator::kMaxWordLength)
      return false;

    const bool may_split =
        word && (metrics.hyphenator || has_soft_hyphen) &&
        metrics.hyphen_advance > 0 &&
        end - start >= static_cast<size_t>(metrics.hyphen_min_word);
    const uint16_t initial = may_split ? 0 : 1;
    work->splits[word + 1] = {initial, initial};
    while (i < run.size() && run[i].text.whitespace)
      ++i;
    const int next_px = px + (i < run.size() ? metrics.spaceadvance : 0);
    work->points[work->point_count++] = {
        px, next_px, static_cast<uint16_t>(i), static_cast<uint8_t>(word),
        WordBoundary};
    px = next_px;
  }

  work->words = work->point_count - 1;
  return work->words > 1;
}

// A zero end means the word has not yet been checked. An empty range
// represents a word with no usable split.
bool EnsureSplits(Workspace *work, size_t word,
                  const std::vector<text_layout_utils::ShapedGlyph> &run,
                  const FlowEmitMetrics &metrics) {
  Splits &range = work->splits[word];
  if (range.end)
    return true;
  range.begin = range.end = work->point_count;
  const Point &before = work->points[word - 1];
  const Point &after = work->points[word];
  const size_t start = before.index;
  size_t end = after.index;
  while (end > start && run[end - 1].text.whitespace)
    --end;
  uint8_t breaks[hyphenation::Hyphenator::kMaxWordLength] = {};
  if (!CollectHyphenationBreaks(run, start, end, metrics, breaks))
    return true;
  int px = before.start_px;
  for (size_t i = start; i + 1 < end; ++i) {
    px += run[i].advance;
    if (!breaks[i - start])
      continue;
    if (!run[i + 1].text.grapheme_start || px <= before.start_px ||
        px >= after.end_px || work->point_count == kMaxPoints)
      return false;
    const BreakKind kind =
        run[i].text.codepoint == 0x00AD ? SoftHyphen : PatternBreak;
    work->points[work->point_count++] = {
        px, px, static_cast<uint16_t>(i + 1), after.word, kind};
  }
  range.end = work->point_count;
  return true;
}

size_t FirstWord(const Point *points, size_t start) {
  return points[start].word + 1 +
         (start != 0 && points[start].kind == WordBoundary);
}

int GapCount(const Point *points, size_t start, size_t end) {
  return points[end].word + 1 - FirstWord(points, start);
}

int NaturalWidth(const Point *points, size_t start, size_t end) {
  return points[end].end_px - points[start].start_px;
}

struct LineCost {
  uint64_t score;
  int max_extra;
  bool single;
};

LineCost ScoreLine(int slack, int gaps, int space, BreakKind kind,
                   int incoming_streak) {
  // Both slack and the total width of spaces fit within the 1024px guard.
  // Keep the division 32-bit on ARM; only the accumulated score needs 64.
  const unsigned scaled_slack = slack * slack * 100;
  const unsigned full_space = gaps * space;
  LineCost cost = {gaps ? scaled_slack / (full_space * full_space) : 10000,
                   gaps ? (slack + gaps - 1) / gaps : 0, gaps == 0};
  if (kind != WordBoundary)
    cost.score += (kind == SoftHyphen ? 15 : 50) +
                  (incoming_streak > 0 ? 150 : 0);
  return cost;
}

struct GreedyResult {
  size_t lines;
  uint64_t score;
  int max_extra;
  int singles;
};

bool MeasureGreedy(Workspace &work,
                   const std::vector<text_layout_utils::ShapedGlyph> &run,
                   int first_width, int line_width,
                   const FlowEmitMetrics &metrics, int max_streak,
                   GreedyResult *result) {
  const Point *points = work.points;
  const size_t last = work.words;
  size_t start = 0;
  int streak = 0;
  while (start != last) {
    const int width = start ? line_width : first_width;
    size_t end = start;
    size_t overflow_word_end = FirstWord(points, start);
    for (; overflow_word_end <= last; ++overflow_word_end) {
      if (NaturalWidth(points, start, overflow_word_end) >= width)
        break;
      end = overflow_word_end;
    }
    // A word that cannot fit on an empty line is outside the simple path.
    if (end == start)
      return false;

    if (end != last && streak < max_streak) {
      if (!EnsureSplits(&work, overflow_word_end, run, metrics))
        return false;
      const Splits &range = work.splits[overflow_word_end];
      for (size_t split = range.end; split-- > range.begin;) {
        const int split_width =
            NaturalWidth(points, start, split) + metrics.hyphen_advance;
        if (split_width < width) {
          end = split;
          break;
        }
      }
    }

    ++result->lines;
    if (end != last) {
      const BreakKind kind = points[end].kind;
      const int natural = NaturalWidth(points, start, end) +
                          (kind == WordBoundary ? 0 : metrics.hyphen_advance);
      const LineCost cost = ScoreLine(width - natural,
                                      GapCount(points, start, end),
                                      metrics.spaceadvance, kind, streak);
      result->score += cost.score;
      result->max_extra = std::max(result->max_extra, cost.max_extra);
      result->singles += cost.single;
      streak = (kind == WordBoundary) ? 0 : streak + 1;
    }
    start = end;
  }
  return true;
}

bool FindBetterBreaks(Workspace *work, const GreedyResult &greedy,
                      const std::vector<text_layout_utils::ShapedGlyph> &run,
                      const FlowEmitMetrics &metrics, int first_width,
                      int line_width, int max_streak, JustifyPlan *out) {
  const size_t last = work->words;
  const size_t state_count = work->point_count * 2;
  State *current = work->layers[0];
  State *next = work->layers[1];
  const State unreachable = {kUnreachable, 0, 0, 0};
  // Only visit states in the reachable interval. Reset each layer after
  // consuming it, so the same storage is ready again two lines later.
  std::fill(current, current + state_count, unreachable);
  std::fill(next, next + state_count, unreachable);
  size_t first = 0, limit = 1;
  current[0] = {0, 0, 0, 0};
  size_t trace_size = 1;
  size_t transitions = 0;
  for (size_t line = 0; line < greedy.lines; ++line) {
    size_t next_first = kMaxPoints * 2, next_limit = 0;
    const int remaining = static_cast<int>(greedy.lines - line - 1);
    // Each remaining line can consume at most its width plus a dropped space.
    const int min_start_px = work->points[last].end_px -
                             remaining * (line_width - 1 + metrics.spaceadvance);
    const bool final_line = (line + 1 == greedy.lines);
    const int width = line ? line_width : first_width;
    for (size_t state = first; state < limit; ++state) {
      const State &from = current[state];
      if (from.score == kUnreachable)
        continue;
      const size_t start = state / 2;
      const int streak = work->points[start].kind == WordBoundary
                             ? 0
                             : 1 + (state % 2);
      auto consider = [&](size_t end, int natural, int gaps) {
        const BreakKind kind = work->points[end].kind;
        const bool hyphen = kind != WordBoundary;
        if (natural >= width || work->points[end].start_px < min_start_px ||
            (!final_line && gaps && width - natural > gaps * greedy.max_extra))
          return;
        const LineCost cost = final_line
                                  ? LineCost{0, 0, false}
                                  : ScoreLine(width - natural, gaps,
                                              metrics.spaceadvance, kind,
                                              streak);
        const uint64_t score = from.score + cost.score;
        const int singles = from.singles + cost.single;
        const int hyphens = from.hyphens + hyphen;
        if (score >= greedy.score || singles > greedy.singles)
          return;
        // A regular endpoint has streak zero. A hyphenated endpoint uses one
        // state for the first hyphen and the other for the second.
        const size_t index = 2 * end + (hyphen && streak > 0);
        State &target = next[index];
        if (score < target.score ||
            (score == target.score &&
             (singles < target.singles ||
              (singles == target.singles && hyphens < target.hyphens)))) {
          next_first = std::min(next_first, index);
          next_limit = std::max(next_limit, index + 1);
          target = {score, from.parent, static_cast<uint8_t>(singles),
                    static_cast<uint8_t>(hyphens)};
        }
      };
      if (final_line) {
        consider(last, NaturalWidth(work->points, start, last), 0);
        continue;
      }

      const size_t first_word = FirstWord(work->points, start);
      for (size_t word = first_word; word <= last; ++word) {
        if (++transitions > kMaxTransitions)
          return false;
        const int natural = NaturalWidth(work->points, start, word);
        const int gaps = word - first_word;
        // Splitting only makes a line shorter (plus the visible hyphen).
        // Skip the dictionary when even the whole word leaves too much slack.
        if (gaps && streak < max_streak &&
            natural + metrics.hyphen_advance >= width - gaps * greedy.max_extra &&
            work->points[word].end_px >= min_start_px) {
          const size_t old_count = work->point_count;
          if (!EnsureSplits(work, word, run, metrics))
            return false;
          for (size_t i = old_count * 2; i < work->point_count * 2; ++i)
            current[i] = next[i] = unreachable;
          const Splits &range = work->splits[word];
          for (size_t i = range.begin; i < range.end; ++i) {
            if (++transitions > kMaxTransitions)
              return false;
            consider(i, NaturalWidth(work->points, start, i) +
                            metrics.hyphen_advance, gaps);
          }
        }
        if (natural >= width)
          break;
        if (word != last)
          consider(word, natural, gaps);
      }
    }
    if (final_line) {
      const State &result = next[last * 2];
      if (result.score == kUnreachable)
        return false;
      out->count = greedy.lines - 1;
      uint16_t trace = result.parent;
      for (size_t i = out->count; i > 0; --i) {
        const TraceEntry &entry = work->trace[trace];
        out->breaks[i - 1] = work->points[entry.point].index;
        trace = entry.parent;
      }
      return true;
    }

    if (!next_limit)
      return false;
    for (size_t state = next_first; state < next_limit; ++state) {
      State &target = next[state];
      if (target.score == kUnreachable)
        continue;
      if (trace_size == kMaxTraceEntries)
        return false;
      work->trace[trace_size] = {
          target.parent, static_cast<uint16_t>(state / 2)};
      target.parent = static_cast<uint16_t>(trace_size++);
    }
    std::fill(current + first, current + limit, unreachable);
    first = next_first;
    limit = next_limit;
    std::swap(current, next);
  }
  return false;
}

} // namespace

bool BuildJustifyPlan(
    const std::vector<text_layout_utils::ShapedGlyph> &run,
    const FlowEmitMetrics &metrics, int right_edge, JustifyPlan *out) {
  if (!out)
    return false;
  out->count = 0;
  if (run.empty() || run.size() > kMaxGlyphs || metrics.spaceadvance <= 0 ||
      metrics.margin_left < metrics.base_margin_left ||
      metrics.margin_left < 0 || right_edge > 1024 ||
      metrics.margin_left >= right_edge)
    return false;

  const int line_width = right_edge - metrics.margin_left;
  if (metrics.spaceadvance >= line_width || metrics.hyphen_advance < 0 ||
      metrics.hyphen_advance >= line_width)
    return false;
  const int indent = std::max(0, metrics.text_indent_px);
  const int first_width = line_width - std::min(indent, line_width - 1);
  const int max_streak = std::min(2, std::max(0, metrics.hyphen_max_streak));
  std::unique_ptr<Workspace> work(new (std::nothrow) Workspace);
  if (!work || !CollectPoints(run, metrics, line_width, work.get()))
    return false;

  GreedyResult greedy = {};
  if (!MeasureGreedy(*work, run, first_width, line_width, metrics, max_streak,
                     &greedy) ||
      greedy.lines < 2 || greedy.lines > kMaxWords || !greedy.score)
    return false;
  return FindBetterBreaks(work.get(), greedy, run, metrics, first_width,
                          line_width, max_streak, out);
}

} // namespace book_xml_text_emit
