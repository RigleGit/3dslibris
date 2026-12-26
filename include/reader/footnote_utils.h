/*
    3dslibris - footnote_utils.h

    Footnote detection and note-text extraction for the reflow reader.
    Pure helpers (no platform calls) so host tests can cover them.

    Detection
    - Parse time: a link whose element carries epub:type="noteref",
      role="doc-noteref" or (FB2) type="note" is stored with a leading
      kNoteHrefMarker in the page-cache href table. Old caches simply lack the
      marker and fall back to the heuristic below.
    - Run time (heuristic): a link whose visible text looks like a note label
      (short, no spaces: "1", "[12]", "*", "a") whose target page holds a block
      that starts with that label and is shorter than kHeuristicMaxChars.

    Pages have no intra-page anchor offset, so the note start is located by
    matching the link label at the start of a block of the target page.
*/

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace footnote_utils {

extern const char kNoteHrefMarker; // '\x01', prefix of a note link href

// Unmarked (heuristic) notes longer than this are treated as ordinary links.
static const size_t kHeuristicMaxChars = 600;
// Marked notes longer than this are truncated with an ellipsis.
static const size_t kMarkedMaxChars = 2000;
static const size_t kMaxLabelChars = 6;

std::string MarkNoteHref(const std::string &href);
bool IsMarkedNoteHref(const std::string &href);
std::string StripNoteMarker(const std::string &href);

// attr is the expat attribute list of an <a> element.
bool AttrsMarkNoteRef(const char **attr);

// Visible text of the link whose first glyph token is at `offset`. Stops at
// TEXT_LINK_END, a line break or kMaxLabelChars + 1 characters.
bool ExtractLinkLabel(const uint32_t *tokens, size_t length, size_t offset,
                      std::vector<uint32_t> *label);

// Short, space-free text such as "1", "[12]", "*" or "a".
bool LooksLikeNoteLabel(const std::vector<uint32_t> &label);

// Text of the note whose block starts with `label` on a page. `marked` links
// may fall back to a short whole page and may exceed the heuristic limit.
// The result is one paragraph with collapsed whitespace and no style tokens.
bool ExtractNote(const uint32_t *tokens, size_t length,
                 const std::vector<uint32_t> &label, bool marked,
                 std::vector<uint32_t> *note);

// The same search without the whole-page fallback, and with the page after it:
// a note can be cut by the end of its page, or have moved to the next one after
// its anchor was placed. `next` may be NULL; the result is then what this page
// holds, and `cut` tells that the note may go on.
bool FindNote(const std::vector<uint32_t> &page,
              const std::vector<uint32_t> *next,
              const std::vector<uint32_t> &label, bool marked,
              std::vector<uint32_t> *note, bool *cut);

// A DOCX note, which can run over several paragraphs: from the line starting
// with `label` ("[3]", "[e1]") to the next note's label or the end of the page.
// `next` is the following page, or NULL; a note that goes on there, or passes
// kMarkedMaxChars, ends with an ellipsis. With the pages' search annotations,
// words hyphenated at a line end are joined again.
bool ExtractDocxNote(const uint32_t *tokens, size_t length,
                     const uint32_t *next, size_t next_length,
                     const std::vector<uint32_t> &label,
                     std::vector<uint32_t> *note,
                     const std::vector<uint32_t> *events = NULL,
                     const std::vector<uint32_t> *next_events = NULL);

bool ContainsRtl(const std::vector<uint32_t> &text);

struct LineSpan {
  size_t begin;
  size_t length;
};
typedef int (*AdvanceFn)(void *context, uint32_t codepoint);
void WrapNote(const std::vector<uint32_t> &text, int width_px, AdvanceFn advance,
              void *context, std::vector<LineSpan> *lines);

int ClampScroll(int scroll, int total_lines, int visible_lines);

} // namespace footnote_utils
