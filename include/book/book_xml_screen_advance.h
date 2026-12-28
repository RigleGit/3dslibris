/*
    3dslibris - book_xml_screen_advance.h

    Screen advancement and block spacing queue. Extracted from book_xml_parser.cpp.

    Covers: linefeed, page/screen overflow, pending block spacing model,
    and the FlushPendingBlockSpacingBeforeContent algorithm.
*/

#pragma once

#include "parse.h"
#include "shared/text_render_layout_utils.h"

struct SpreadCarry;
class Book;
class Text;
struct InlineImageLayoutPlan;

namespace book_xml_css_style_utils {
struct MarginTopResult;
}

namespace book_xml_screen_advance {

// The pen is at the top of a screen that shows nothing yet: no screen opens
// with blank lines.
bool OpensScreen(const parsedata_t *p);

// Height of a line with its spacing.
int LineStep(Text *ts);

// Where the rows of a screen end for rows of this height. Every check of
// whether one still fits asks here.
text_render_layout_utils::ReadingScreenMetrics
ScreenLimits(const parsedata_t *p, int screen, int line_height);

// True if the current line has content and no '\n' closes it yet.
bool IsMidLine(const parsedata_t *p);

// Add TEXT_SCREEN_BREAK unless the page is empty or already ends with one.
void AppendScreenBreakIfNeeded(parsedata_t *p);

// The size the book is set in, under any element that changed it.
unsigned char BookPixelSize(const parsedata_t *p);

// Rows a picture must leave empty under the line above it: the part of its
// tails that reaches further down than the line spacing.
int PictureTopGap(const parsedata_t *p);
// Adds them to a plan that puts the picture on rows of its own on this screen.
void SetPictureTopGap(InlineImageLayoutPlan *plan, int gap);

// Writes the '\n' that ends a line and moves the pen to \a x on the next row.
// The caller checks for overflow.
inline void EndLine(parsedata_t *p, int x, int line_step) {
  parse_append_page_byte(p, '\n');
  p->pen.x = x;
  p->pen.y += line_step;
  p->linebegan = false;
}

// For a line break kept from the source (preformatted text), after its line has
// ended: the paragraph ends with it, and \a next is the line that follows.
void EndParagraphLine(parsedata_t *p, const char *next, unsigned len);

// EndLine at the left margin, except at the top of an empty screen.
void Linefeed(parsedata_t *p);

// True after a blank line or a rule, and on a page that is barely started.
bool Blankline(parsedata_t *p);

// Emit a linefeed only if the current line has content and is not already blank.
void ApplyClearBreak(parsedata_t *p);

// True only when no drawable content has been placed on the current screen/page
// since the last advance. Checking pen.y is not sufficient; use this instead.
bool IsCurrentReadingScreenVisuallyEmpty(const parsedata_t *p);

// Zero out all pending block-spacing state.
void ClearPendingBlockSpacing(parsedata_t *p);

// If the current pen position would push past the bottom margin after
// adding lineheight, commit the current screen to a Page (if screen==1)
// or emit a TEXT_SCREEN_BREAK marker (if screen==0) and reset pen.
void AdvanceParsedPageOnOverflow(parsedata_t *p, int lineheight);

// Commit the current screen/page and reset pen to the top of the next screen.
// \a restore_pre is false for a plain text stream, whose <pre> on the stack is
// no element of the document and marks no page.
void AdvanceParsedScreen(parsedata_t *p, bool restore_pre = true);

// The page buffer becomes a page of the book, whichever screen it was on, and
// the next one starts at the top of its first screen with everything in force
// written again.
void ClosePage(parsedata_t *p, bool restore_pre = true);

// Append the page held in p->spread_carry (if any) to the book. Every path
// that appends a page of the current document calls this first, so the held
// page keeps its place ahead of the document's own pages.
void FlushSpreadCarry(parsedata_t *p);

// Same for owners of the carry that have no parser state (end of a spine).
// Anchors held with the page are registered on the page that follows it, or
// on the held page itself when nothing follows (\a last_page).
void FlushSpreadCarryToBook(Book *book, SpreadCarry *carry, bool last_page);

// Record an anchor of the current document: registered at once, or held with
// the carry when a page is pending so it resolves to where the content lands.
// A TOC fragment target first flushes the carry so its chapter opens a page.
void RegisterAnchor(parsedata_t *p, const char *anchor_id);

// Hold the current page, whose first screen has content, instead of appending
// it, so a full-page image that comes next can take its free second screen.
// Needs p->spread_carry and screen 0 with drawable content. Resets the page
// buffer like a flush. Returns false (and does nothing) otherwise.
bool HoldPageForSpreadBreak(parsedata_t *p, bool barrier);

// Move the held page in front of the current (still empty) page buffer and
// continue on its second screen. Returns false when the held page cannot be
// combined with the buffer; the caller then flushes it.
bool MergeSpreadCarryOntoSecondScreen(parsedata_t *p);

// Force a page break unconditionally (used for CSS page-break-before/after).
void ForcePageBreak(parsedata_t *p);

// Force a full logical page break. Ensures the next content starts at the top
// of screen 0 (new Page), not at the top of screen 1.
void ForceHardPageBreak(parsedata_t *p);

// Queue layout-only block spacing (mandatory break + optional extra lines).
// lines >= 1. from_css=true when sourced from an explicit CSS margin property.
void QueueBlockSpacingLines(parsedata_t *p, int lines, const char *tag,
                            const char *reason, bool from_css);

// Suppress optional spacing only (mandatory break is preserved).
void SuppressPendingBlockSpacingFromCss(parsedata_t *p, const char *tag,
                                        const char *reason);

// Queue spacing derived from a parsed CSS margin value.
void QueueBlockSpacingFromMarginResult(
    parsedata_t *p, const char *tag, const char *reason,
    const book_xml_css_style_utils::MarginTopResult &mtr,
    int line_h, int default_lf);

// Flush all pending block spacing just before real content is emitted.
// Uses the two-phase content-aware algorithm (see implementation for details).
void FlushPendingBlockSpacingBeforeContent(parsedata_t *p,
                                           const char *next_tag);

} // namespace book_xml_screen_advance
