/*
    3dslibris - footnote_utils.cpp

    Footnote detection and note-text extraction. See footnote_utils.h.
*/

#include "reader/footnote_utils.h"

#include <algorithm>
#include <string.h>
#include <strings.h>

#include "book/page_search_data.h"
#include "shared/text_token_constants.h"
#include "shared/text_token_utils.h"

namespace footnote_utils {

const char kNoteHrefMarker = '\x01';

namespace {

static const uint32_t kEllipsis = 0x2026;

static bool IsSpace(uint32_t c) { return c == ' '; }

static bool IsWordChar(uint32_t c) {
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
         (c >= 'a' && c <= 'z') || (c >= 0xC0 && c <= 0x24F) ||
         (c >= 0x370 && c <= 0x52F);
}

static bool IsDigit(uint32_t c) { return c >= '0' && c <= '9'; }

// Visible text of a page token stream: style/layout tokens removed, a wrap
// newline (TEXT_SOFT_WRAP + '\n') turned into a space, hard newlines kept.
// `events` (optional) marks the hyphens added by layout: they and their line
// end are dropped.
static void Flatten(const uint32_t *t, size_t n, std::vector<uint32_t> *out,
                    bool *has_soft,
                    const std::vector<uint32_t> *events = NULL) {
  bool soft = false;
  *has_soft = false;
  out->reserve(n);
  for (size_t i = 0; i < n; ++i) {
    const uint32_t c = t[i];
    if (c == '-' && events &&
        (page_search::FlagsAt(*events, (uint32_t)i) & page_search::Skip)) {
      if (i + 1 < n && t[i + 1] == TEXT_SOFT_WRAP) {
        *has_soft = true;
        ++i;
      }
      if (i + 1 < n && t[i + 1] == '\n')
        ++i;
      soft = false;
      continue;
    }
    if (c == TEXT_SOFT_WRAP) {
      soft = true;
      *has_soft = true;
      continue;
    }
    const unsigned payload = text_token_utils::PayloadWords(c);
    if (payload) {
      i += payload;
      soft = false;
      continue;
    }
    if (c == '\n') {
      out->push_back(soft ? ' ' : '\n');
      soft = false;
      continue;
    }
    soft = false;
    if (c == '\t' || c == 0xA0) {
      out->push_back(' ');
      continue;
    }
    if (c < 32 || c >= 0x110000)
      continue;
    out->push_back(c);
  }
}

static bool LooksLikeLabelStart(const std::vector<uint32_t> &f, size_t j) {
  if (j >= f.size())
    return false;
  const uint32_t c = f[j];
  if (IsDigit(c) || c == '[' || c == '*' || c == 0x2020 || c == 0x2021 ||
      c == 0xA7 || c == 0xB6)
    return true;
  return c == '(' && j + 1 < f.size() && IsDigit(f[j + 1]);
}

// Label without surrounding brackets/punctuation: "[12]." -> "12".
static std::vector<uint32_t> LabelCore(const std::vector<uint32_t> &label) {
  size_t b = 0, e = label.size();
  while (b < e && (IsSpace(label[b]) || label[b] == '[' || label[b] == '('))
    ++b;
  while (e > b && (IsSpace(label[e - 1]) || label[e - 1] == ']' ||
                   label[e - 1] == ')' || label[e - 1] == '.' ||
                   label[e - 1] == ':'))
    --e;
  return std::vector<uint32_t>(label.begin() + b, label.begin() + e);
}

// Returns the index just past the label when `core` starts the block at s.
static bool MatchLabelAt(const std::vector<uint32_t> &f, size_t s,
                         const std::vector<uint32_t> &core, size_t *after) {
  size_t p = s;
  while (p < f.size() && IsSpace(f[p]))
    ++p;
  if (p < f.size() && (f[p] == '[' || f[p] == '('))
    ++p;
  if (p + core.size() > f.size())
    return false;
  for (size_t k = 0; k < core.size(); ++k)
    if (f[p + k] != core[k])
      return false;
  p += core.size();
  if (p < f.size() && IsWordChar(f[p]))
    return false;
  *after = p;
  return true;
}

// "[3]" or "[e3]", the numbers the DOCX loader gives its notes.
static bool StartsDocxNote(const std::vector<uint32_t> &f, size_t i) {
  if (i >= f.size() || f[i] != '[')
    return false;
  ++i;
  if (i < f.size() && f[i] == 'e')
    ++i;
  const size_t digits = i;
  while (i < f.size() && IsDigit(f[i]))
    ++i;
  return i > digits && i < f.size() && f[i] == ']';
}

static void PushCollapsed(std::vector<uint32_t> *out, uint32_t c) {
  if (c == ' ' && (out->empty() || out->back() == ' '))
    return;
  out->push_back(c);
}

static void TrimNoteTail(std::vector<uint32_t> *out) {
  while (!out->empty()) {
    const uint32_t c = out->back();
    if (c == ' ' || c == 0x21A9 || c == 0x21B5 || c == 0x2191 || c == 0xFE0E ||
        c == 0xFE0F)
      out->pop_back();
    else
      break;
  }
}

static bool LocalNameIs(const char *name, const char *needle) {
  const char *colon = strrchr(name, ':');
  const char *local = colon ? colon + 1 : name;
  return strcasecmp(local, needle) == 0;
}

static bool ValueHasToken(const char *value, const char *token) {
  const size_t tl = strlen(token);
  const char *p = value;
  while (*p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
      ++p;
    const char *s = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
      ++p;
    if ((size_t)(p - s) == tl && strncasecmp(s, token, tl) == 0)
      return true;
  }
  return false;
}

} // namespace

std::string MarkNoteHref(const std::string &href) {
  if (href.empty() || href[0] == kNoteHrefMarker)
    return href;
  return std::string(1, kNoteHrefMarker) + href;
}

bool IsMarkedNoteHref(const std::string &href) {
  return !href.empty() && href[0] == kNoteHrefMarker;
}

std::string StripNoteMarker(const std::string &href) {
  return IsMarkedNoteHref(href) ? href.substr(1) : href;
}

bool AttrsMarkNoteRef(const char **attr) {
  for (int i = 0; attr && attr[i]; i += 2) {
    const char *value = attr[i + 1];
    if (!value)
      continue;
    if (LocalNameIs(attr[i], "type")) {
      // epub:type="noteref" (may carry other tokens); FB2 <a type="note">.
      if (ValueHasToken(value, "noteref") || ValueHasToken(value, "note"))
        return true;
    } else if (LocalNameIs(attr[i], "role")) {
      if (ValueHasToken(value, "doc-noteref"))
        return true;
    }
  }
  return false;
}

bool ExtractLinkLabel(const uint32_t *tokens, size_t length, size_t offset,
                      std::vector<uint32_t> *label) {
  if (!tokens || !label)
    return false;
  label->clear();
  for (size_t i = offset; i < length; ++i) {
    const uint32_t c = tokens[i];
    if (c == TEXT_LINK_END || c == '\n')
      break;
    const unsigned payload = text_token_utils::PayloadWords(c);
    if (payload) {
      i += payload;
      continue;
    }
    if (c == TEXT_SOFT_WRAP || c < 32 || c >= 0x110000)
      continue;
    if (label->size() >= kMaxLabelChars + 1)
      break;
    label->push_back(c == 0xA0 ? ' ' : c);
  }
  while (!label->empty() && IsSpace(label->back()))
    label->pop_back();
  size_t lead = 0;
  while (lead < label->size() && IsSpace((*label)[lead]))
    ++lead;
  label->erase(label->begin(), label->begin() + lead);
  return !label->empty();
}

bool LooksLikeNoteLabel(const std::vector<uint32_t> &label) {
  if (label.empty() || label.size() > kMaxLabelChars)
    return false;
  bool all_alpha = true;
  for (size_t i = 0; i < label.size(); ++i) {
    if (IsSpace(label[i]))
      return false;
    if (!((label[i] >= 'A' && label[i] <= 'Z') ||
          (label[i] >= 'a' && label[i] <= 'z')))
      all_alpha = false;
  }
  return !(all_alpha && label.size() > 3);
}

// The note that starts with `label` at the start of a block no later than
// `last_start`. `open_end`: the text ran out before the block did.
static bool NoteAt(const std::vector<uint32_t> &flat, bool has_soft,
                   size_t last_start, const std::vector<uint32_t> &label,
                   bool marked, std::vector<uint32_t> *note, bool *found,
                   bool *open_end) {
  note->clear();
  *found = false;
  *open_end = true;
  const size_t cap = marked ? kMarkedMaxChars : kHeuristicMaxChars;
  const std::vector<uint32_t> core = LabelCore(label);
  if (core.empty())
    return false;
  size_t start = 0, label_end = 0;
  for (size_t s = 0; s <= last_start && s <= flat.size() && !*found; ++s) {
    if (s != 0 && flat[s - 1] != '\n')
      continue;
    if (MatchLabelAt(flat, s, core, &label_end)) {
      start = s;
      *found = true;
    }
  }
  if (!*found)
    return false;

  bool content = false;
  for (size_t i = start; i < flat.size(); ++i) {
    const uint32_t c = flat[i];
    if (c == '\n') {
      bool boundary = true;
      if (!has_soft) {
        // Old pages cannot tell wrapped lines from paragraph ends: the block
        // continues unless a blank line or a new label follows.
        size_t j = i + 1;
        while (j < flat.size() && IsSpace(flat[j]))
          ++j;
        boundary = j >= flat.size() || flat[j] == '\n' ||
                   LooksLikeLabelStart(flat, j);
      }
      if (boundary && content) {
        *open_end = false;
        break;
      }
      PushCollapsed(note, ' ');
      continue;
    }
    PushCollapsed(note, c);
    if (i >= label_end && !IsSpace(c))
      content = true;
    if (note->size() > cap) {
      if (!marked) {
        note->clear();
        return false;
      }
      note->resize(cap);
      note->push_back(kEllipsis);
      return true;
    }
  }
  TrimNoteTail(note);
  if (!content || note->empty()) {
    note->clear();
    return false;
  }
  return true;
}

bool ExtractNote(const uint32_t *tokens, size_t length,
                 const std::vector<uint32_t> &label, bool marked,
                 std::vector<uint32_t> *note) {
  if (!tokens || !note)
    return false;
  std::vector<uint32_t> flat;
  bool has_soft = false, found = false, open_end = false;
  Flatten(tokens, length, &flat, &has_soft);
  if (NoteAt(flat, has_soft, flat.size(), label, marked, note, &found,
             &open_end))
    return true;
  // Marked notes on a nearly empty page: the whole page is the note.
  if (found || !marked)
    return false;
  for (size_t i = 0; i < flat.size(); ++i)
    PushCollapsed(note, flat[i] == '\n' ? ' ' : flat[i]);
  TrimNoteTail(note);
  if (note->empty() || note->size() > kMarkedMaxChars) {
    note->clear();
    return false;
  }
  return true;
}

bool FindNote(const std::vector<uint32_t> &page,
              const std::vector<uint32_t> *next,
              const std::vector<uint32_t> &label, bool marked,
              std::vector<uint32_t> *note, bool *cut) {
  if (!note || !cut)
    return false;
  *cut = false;
  std::vector<uint32_t> flat;
  bool has_soft = false, found = false;
  Flatten(page.data(), page.size(), &flat, &has_soft);
  size_t last_start = flat.size();
  if (next) {
    std::vector<uint32_t> more;
    bool more_soft = false;
    Flatten(next->data(), next->size(), &more, &more_soft);
    has_soft = has_soft || more_soft;
    size_t first = 0;
    while (first < more.size() && (IsSpace(more[first]) || more[first] == '\n'))
      ++first;
    // A line that wraps at the end of the page goes on in the next one.
    last_start = flat.size();
    flat.insert(flat.end(), more.begin() + first, more.end());
  }
  bool open_end = false;
  const bool ok = NoteAt(flat, has_soft, last_start, label, marked, note,
                         &found, &open_end);
  *cut = ok && open_end;
  return ok;
}

bool ExtractDocxNote(const uint32_t *tokens, size_t length,
                     const uint32_t *next, size_t next_length,
                     const std::vector<uint32_t> &label,
                     std::vector<uint32_t> *note,
                     const std::vector<uint32_t> *events,
                     const std::vector<uint32_t> *next_events) {
  if (!tokens || !note || label.empty())
    return false;
  note->clear();
  std::vector<uint32_t> flat;
  bool has_soft = false;
  Flatten(tokens, length, &flat, &has_soft, events);

  size_t start = 0;
  for (; start < flat.size(); ++start) {
    if ((start == 0 || flat[start - 1] == '\n') &&
        label.size() <= flat.size() - start &&
        std::equal(label.begin(), label.end(), flat.begin() + start))
      break;
  }

  bool content = false, ended = false;
  for (size_t i = start; i < flat.size(); ++i) {
    const uint32_t c = flat[i];
    const bool in_label = i < start + label.size();
    if (!in_label && flat[i - 1] == '\n' && StartsDocxNote(flat, i)) {
      ended = true;
      break;
    }
    PushCollapsed(note, c == '\n' ? ' ' : c);
    content = content || (!in_label && c != ' ' && c != '\n');
    if (note->size() > kMarkedMaxChars) {
      note->resize(kMarkedMaxChars);
      note->push_back(kEllipsis);
      return true;
    }
  }
  TrimNoteTail(note);
  if (!content) {
    note->clear();
    return false;
  }
  // No other note after it here: it goes on if the next page does not open
  // with one.
  if (!ended && next) {
    std::vector<uint32_t> more;
    Flatten(next, next_length, &more, &has_soft, next_events);
    size_t i = 0;
    while (i < more.size() && (more[i] == ' ' || more[i] == '\n'))
      ++i;
    if (i < more.size() && !StartsDocxNote(more, i))
      note->push_back(kEllipsis);
  }
  return true;
}

bool ContainsRtl(const std::vector<uint32_t> &text) {
  for (size_t i = 0; i < text.size(); ++i) {
    const uint32_t c = text[i];
    if ((c >= 0x0590 && c <= 0x08FF) || (c >= 0xFB1D && c <= 0xFDFF) ||
        (c >= 0xFE70 && c <= 0xFEFF) || (c >= 0x10800 && c <= 0x10FFF))
      return true;
  }
  return false;
}

void WrapNote(const std::vector<uint32_t> &text, int width_px, AdvanceFn advance,
              void *context, std::vector<LineSpan> *lines) {
  if (!lines)
    return;
  lines->clear();
  const size_t n = text.size();
  size_t i = 0;
  while (i < n) {
    while (i < n && text[i] == ' ')
      ++i;
    if (i >= n)
      break;
    const size_t begin = i;
    size_t last_space = (size_t)-1;
    int w = 0;
    size_t j = begin;
    bool broke = false;
    for (; j < n; ++j) {
      const uint32_t c = text[j];
      const int a = advance ? advance(context, c) : 1;
      if (c == ' ')
        last_space = j;
      if (w + a > width_px && j > begin) {
        broke = true;
        break;
      }
      w += a;
    }
    size_t len, next;
    if (!broke) {
      len = n - begin;
      next = n;
    } else if (last_space != (size_t)-1 && last_space > begin) {
      len = last_space - begin;
      next = last_space + 1;
    } else {
      len = j - begin;
      next = j;
    }
    while (len > 0 && text[begin + len - 1] == ' ')
      --len;
    LineSpan span = {begin, len};
    lines->push_back(span);
    i = next;
  }
}

int ClampScroll(int scroll, int total_lines, int visible_lines) {
  int max_scroll = total_lines - visible_lines;
  if (max_scroll < 0)
    max_scroll = 0;
  if (scroll > max_scroll)
    scroll = max_scroll;
  if (scroll < 0)
    scroll = 0;
  return scroll;
}

} // namespace footnote_utils
