#include "book/bidi_line_order.h"

#include <algorithm>

#include "book/inline_image_layout.h"
#include "book/page_buffer_utils.h"
#include "shared/text_bidi_utils.h"
#include "shared/text_token_utils.h"

extern "C" {
#include "mupdf/ucdn.h"
}

namespace bidi_line_order {
namespace {

// Everything a glyph is drawn with that a token can change.
struct Style {
  bool bold, italic, mono, underline, overline, strike, superscript, subscript;
  u32 underline_style, link, color, background, size;
};

// Applies the style token at `token`; false if it is not one.
bool ApplyStyleToken(const u32 *token, u32 value, Style *s) {
  switch (*token) {
  case TEXT_BOLD_ON: s->bold = true; break;
  case TEXT_BOLD_OFF: s->bold = false; break;
  case TEXT_ITALIC_ON: s->italic = true; break;
  case TEXT_ITALIC_OFF: s->italic = false; break;
  case TEXT_MONO_ON: s->mono = true; break;
  case TEXT_MONO_OFF: s->mono = false; break;
  case TEXT_UNDERLINE_ON: s->underline = true; break;
  case TEXT_UNDERLINE_OFF: s->underline = false; break;
  case TEXT_UNDERLINE_STYLE: s->underline_style = value; break;
  case TEXT_OVERLINE_ON: s->overline = true; break;
  case TEXT_OVERLINE_OFF: s->overline = false; break;
  case TEXT_STRIKETHROUGH_ON: s->strike = true; break;
  case TEXT_STRIKETHROUGH_OFF: s->strike = false; break;
  case TEXT_SUPERSCRIPT_ON: s->superscript = true; break;
  case TEXT_SUPERSCRIPT_OFF: s->superscript = false; break;
  case TEXT_SUBSCRIPT_ON: s->subscript = true; break;
  case TEXT_SUBSCRIPT_OFF: s->subscript = false; break;
  case TEXT_LINK_START: s->link = value; break;
  case TEXT_LINK_END: s->link = 0; break;
  case TEXT_COLOR: s->color = value; break;
  case TEXT_BG_COLOR: s->background = value; break;
  case TEXT_FONT_SIZE: s->size = value; break;
  default: return false;
  }
  return true;
}

// A letter, or a picture inside a line, with the style it is drawn in.
struct Item {
  int at;    // input position
  int words; // tokens it takes
  u32 cp;
  Style style;
};

class Rewriter {
public:
  Rewriter(const u32 *buf, int len, const page_search::Events &events)
      : buf_(buf), len_(len), events_(events), in_rtl_(len + 1, false),
        out_rtl_(false), pending_(0) {
    bool rtl = false;
    size_t next = 0;
    for (int i = 0; i <= len; ++i) {
      while (next < events.size() && (int)(events[next] >> 5) <= i) {
        if (events[next] & page_search::RtlEnd)
          rtl = false;
        if (events[next] & page_search::RtlStart)
          rtl = true;
        ++next;
      }
      in_rtl_[i] = rtl;
    }
  }

  void Token(u32 value) { out.push_back(value); }

  // A token taken from the input, with what search knows about it.
  void Copy(int at, int words) {
    Mark(at);
    for (int k = 0; k < words && at + k < len_; ++k)
      out.push_back(buf_[at + k]);
  }

  // Keeps the flags of a token that is not copied for the next one that is.
  void Drop(int at) {
    pending_ |= page_search::FlagsAt(events_, at) &
                ~(page_search::RtlStart | page_search::RtlEnd);
  }

  void Finish() {
    Drop(len_);
    Annotate(pending_ | (out_rtl_ ? page_search::RtlEnd : 0));
  }

  // Writes the tokens that turn style `from` into `to`.
  void Change(const Style &from, const Style &to) {
    if (from.link != to.link) {
      if (from.link)
        Token(TEXT_LINK_END);
      if (to.link)
        Pair(TEXT_LINK_START, to.link);
    }
    if (from.size != to.size)
      Pair(TEXT_FONT_SIZE, to.size);
    Toggle(from.bold, to.bold, TEXT_BOLD_ON, TEXT_BOLD_OFF);
    Toggle(from.italic, to.italic, TEXT_ITALIC_ON, TEXT_ITALIC_OFF);
    Toggle(from.mono, to.mono, TEXT_MONO_ON, TEXT_MONO_OFF);
    Toggle(from.superscript, to.superscript, TEXT_SUPERSCRIPT_ON,
           TEXT_SUPERSCRIPT_OFF);
    Toggle(from.subscript, to.subscript, TEXT_SUBSCRIPT_ON,
           TEXT_SUBSCRIPT_OFF);
    Toggle(from.strike, to.strike, TEXT_STRIKETHROUGH_ON,
           TEXT_STRIKETHROUGH_OFF);
    Toggle(from.overline, to.overline, TEXT_OVERLINE_ON, TEXT_OVERLINE_OFF);
    if (from.underline != to.underline ||
        (to.underline && from.underline_style != to.underline_style)) {
      if (from.underline)
        Token(TEXT_UNDERLINE_OFF);
      if (to.underline) {
        Token(TEXT_UNDERLINE_ON);
        Pair(TEXT_UNDERLINE_STYLE, to.underline_style);
      }
    }
    if (from.color != to.color)
      Pair(TEXT_COLOR, to.color);
    if (from.background != to.background)
      Pair(TEXT_BG_COLOR, to.background);
  }

  std::vector<u32> out;
  page_search::Events out_events;

private:
  void Pair(u32 token, u32 value) {
    Token(token);
    Token(value);
  }
  void Toggle(bool from, bool to, u32 on, u32 off) {
    if (from != to)
      Token(to ? on : off);
  }
  void Mark(int at) {
    unsigned flags =
        pending_ | (page_search::FlagsAt(events_, at) &
                    ~(page_search::RtlStart | page_search::RtlEnd));
    pending_ = 0;
    if (in_rtl_[at] != out_rtl_) {
      out_rtl_ = in_rtl_[at];
      flags |= out_rtl_ ? page_search::RtlStart : page_search::RtlEnd;
    }
    Annotate(flags);
  }
  void Annotate(unsigned flags) {
    if (flags)
      page_search::Annotate(out_events, (u32)out.size(), flags);
  }

  const u32 *buf_;
  int len_;
  const page_search::Events &events_;
  std::vector<bool> in_rtl_;
  bool out_rtl_;
  unsigned pending_;
};

// Rules L1, L2 and L4 of UAX#9 for one line, given its base direction.
void WriteLine(Rewriter *w, std::vector<Item> &items, bool rtl_base,
               Style *written) {
  // Spaces that end a right-to-left line would open it on the left.
  while (rtl_base && !items.empty() && items.back().cp == ' ') {
    w->Drop(items.back().at);
    items.pop_back();
  }
  if (items.empty())
    return;
  const size_t n = items.size();
  std::vector<uint32_t> cps(n);
  for (size_t i = 0; i < n; ++i)
    cps[i] = items[i].cp;
  std::vector<text_bidi_utils::BidiRun> runs;
  text_bidi_utils::AnalyzeBidiRuns(cps.data(), n, &runs, rtl_base ? 1 : 0);
  std::vector<int> levels(n, rtl_base ? 1 : 0);
  for (size_t r = 0; r < runs.size(); ++r)
    for (size_t i = runs[r].start; i < runs[r].start + runs[r].length && i < n;
         ++i)
      levels[i] = runs[r].bidi_level;
  for (size_t i = n; i > 0 && cps[i - 1] == ' '; --i)
    levels[i - 1] = rtl_base ? 1 : 0;
  std::vector<size_t> order(n);
  int highest = 0;
  for (size_t i = 0; i < n; ++i) {
    order[i] = i;
    highest = std::max(highest, levels[i]);
  }
  for (int level = highest; level >= 1; --level) {
    for (size_t i = 0; i < n;) {
      size_t end = i;
      while (end < n && levels[order[end]] >= level)
        ++end;
      if (end > i)
        std::reverse(order.begin() + i, order.begin() + end);
      i = end + 1;
    }
  }
  for (size_t i = 0; i < n; ++i) {
    const Item &item = items[order[i]];
    w->Change(*written, item.style);
    *written = item.style;
    const size_t start = w->out.size();
    w->Copy(item.at, item.words);
    if (item.words == 1 && (levels[order[i]] & 1))
      w->out[start] = ucdn_mirror(item.cp);
  }
}

} // namespace

bool Apply(const u32 *buf, int len, const page_search::Events &events,
           u32 book_pixel_size, std::vector<u32> *out,
           page_search::Events *out_events) {
  // A page with nothing right-to-left on it stays as it was laid out.
  bool any = false;
  for (int i = 0; i < len && !any;
       i = text_token_utils::NextToken(buf, len, i))
    any = buf[i] == TEXT_PARAGRAPH_RTL ||
          (!text_token_utils::IsLayoutToken(buf[i]) &&
           text_bidi_utils::ContainsRTL(buf + i, 1));
  if (!any)
    return false;

  Rewriter w(buf, len, events);
  Style style = {};
  style.size = book_pixel_size;
  Style line_style = style; // at the first token of the line being read
  std::vector<Item> line;
  bool rtl_base = false;
  bool needs_order = false;
  int line_start = 0;

  const auto finish_line = [&](int end) {
    if (needs_order || (rtl_base && !line.empty())) {
      Style written = line_style;
      // Tokens that are not a letter's style stay out of the line.
      WriteLine(&w, line, rtl_base, &written);
      w.Change(written, style);
    } else {
      for (int i = line_start; i < end;) {
        const int next = text_token_utils::NextToken(buf, len, i);
        w.Copy(i, next - i);
        i = next;
      }
    }
    line.clear();
    needs_order = false;
    line_style = style;
  };

  for (int i = 0; i < len;) {
    const u32 c = buf[i];
    const int next = text_token_utils::NextToken(buf, len, i);
    int item_words = 0;
    u32 item_cp = c;
    if (ApplyStyleToken(buf + i, next - i > 1 ? buf[i + 1] : 0, &style)) {
      i = next;
      continue;
    }
    if (c == TEXT_IMAGE_PLAN && i + INLINE_IMAGE_TOKEN_WORDS <= len &&
        (buf[i + 1] & 3) == INLINE_IMAGE_LAYOUT_INLINE) {
      item_words = INLINE_IMAGE_TOKEN_WORDS;
      item_cp = 0xFFFC;
    } else if ((c >= ' ' && !text_token_utils::IsLayoutToken(c)) ||
               c == '\t') {
      item_words = 1;
      needs_order =
          needs_order || text_bidi_utils::ContainsRTL(buf + i, 1);
    }
    if (item_words) {
      const Item item = {i, item_words, item_cp, style};
      line.push_back(item);
      i += item_words;
      continue;
    }
    finish_line(i);
    if (c == TEXT_PARAGRAPH_RTL)
      rtl_base = true;
    else if (c == TEXT_PARAGRAPH_LTR)
      rtl_base = false;
    w.Copy(i, next - i);
    i = next;
    line_start = i;
  }
  finish_line(len);
  w.Finish();
  // A page the caches would refuse stays in reading order.
  if (w.out.size() > page_buffer_utils::kMaxStoredPageWords)
    return false;
  out->swap(w.out);
  out_events->swap(w.out_events);
  return true;
}

} // namespace bidi_line_order
