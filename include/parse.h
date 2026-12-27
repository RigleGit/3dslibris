#include "book/page_search_data.h"
/*
    3dslibris - parse.h
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Summary:
    - Shared XML/HTML parse state used by EPUB/book content parsers.
    - Declares tag enums and parsing context used to produce flowed pages.
*/

#pragma once

#include <expat.h>
#include <3ds.h>
#include <map>
#include <string>
#include <vector>
#include "book/epub_css_class_map.h"
#include "book/spread_carry.h"
#include "shared/status_reporter.h"
#include "shared/text_layout_utils.h"
#include "shared/text_token_constants.h"

#define PAGEBUFSIZE 4096
static const int LATIN1_ADVANCE_CACHE_SLOTS = 4;

//! Symbols for known XHTML tags.

//! Not all tags here necessary affect rendering.
typedef enum {
	TAG_ANCHOR,
	TAG_ASIDE,
	TAG_BLOCKQUOTE,TAG_BODY,
	TAG_BR,
	TAG_CAPTION,
	TAG_DD,
	TAG_DIV,TAG_DT,
	TAG_FIGURE,
	TAG_H1,TAG_H2,TAG_H3,TAG_H4,TAG_H5,TAG_H6,TAG_HTML,TAG_HEAD,
	TAG_LI,
	TAG_NONE,
	TAG_OL,
	TAG_P,TAG_PRE,
	TAG_SCRIPT,TAG_STYLE,
	TAG_TABLE,TAG_TBODY,TAG_THEAD,TAG_TH,
	TAG_TD,TAG_TITLE,
	TAG_TR,
	TAG_STRONG,TAG_EM,
	TAG_UNDERLINE,TAG_STRIKETHROUGH,
	TAG_SUPERSCRIPT,TAG_SUBSCRIPT,
	TAG_CODE,
	TAG_RUBY,TAG_RT,TAG_RP,
	TAG_UL,TAG_UNKNOWN
} context_t;

//! Expat parsing state.

//! This data structure is made available
//! to all expat callbacks via (void*)data.
typedef struct {
	int x;
	int y;
} parse_pen_t;

static const int PARSE_MAX_OPEN_ELEMENTS = 32;

//! What one open element sets, for as long as it is open.
struct ElementState {
	context_t tag = TAG_NONE;
	bool bold = false;
	bool italic = false;
	bool underline = false;
	bool overline = false;
	bool strikethrough = false;
	bool superscript = false;
	bool subscript = false;
	bool mono = false;
	bool hidden = false;
	//! Turns off what an outer element set.
	bool no_underline = false;
	bool reset_bold = false;
	bool reset_italic = false;
	u8 underline_style = UNDERLINE_STYLE_SOLID;
	u8 text_transform = 0;
	u8 white_space = 0;       // WhiteSpaceMode + 1; 0 = inherited
	u8 font_size = 0;         // applied px for inline font-size; 0 = no change
	u8 font_size_restore = 0; // pre-change px to restore on close; 0 = no change
	u32 color = 0;            // publisher text colour; 0 = none
	u32 bg_color = 0;         // inline background colour; 0 = none
	bool link_active = false;
	bool list_marker_hidden = false;
	bool list_item_pending = false;
	bool heading_font_size_emitted = false;
	bool page_break_after = false;
	bool has_block_text_align = false;
	u16 link_href_id = 0;
	u8 ordered_list_style = 0;
	u8 heading_saved_font_size = 0;
	unsigned int ordered_list_ordinal = 0;
	book_xml_css_style_utils::TextAlign block_text_align =
	    book_xml_css_style_utils::TextAlign::Left;
	int block_margin_left = 0;
	int block_margin_right = 0;
	//! Publisher's bottom margin, applied at the end tag.
	book_xml_css_style_utils::MarginTopResult margin_bottom;
	//! Another block of the same kind was opened inside this one.
	bool holds_same_block = false;
};

// ---------------------------------------------------------------------------
// Pending block-layout spacing model.
//
// Two distinct concepts are tracked separately:
//
// 1. line_break (mandatory):
//    The next block must start on a new visual line.  Set whenever any
//    block-level element ends or begins.  Flushed just before real content
//    by emitting one real linefeed if the current line has drawable content
//    (linebegan == true).  Cannot be suppressed by CSS margin rules.
//
// 2. blank_lines (optional):
//    Extra blank lines of vertical spacing beyond the mandatory break.
//    Collapses (max-collapse): new value = max(current, new).
//    CSS margin > 0 raises it.  CSS margin == 0 or negative suppresses it.
//    Discarded at the top of a truly empty screen/page.
//    Content-aware rule: never consumes the last available slot.
//
// Screen state:
//    current_screen_has_drawable_content tracks whether any drawable text/
//    image/hr has been emitted since the last screen or page advance.
//    Used to distinguish "top of fresh screen" (discard optional spacing)
//    from "first-line baseline after drawing content" (keep pending).
//    Note: pen.y == top_y is NOT sufficient — text drawn at the first baseline
//    does not advance pen.y until the next linefeed, so pen.y == top_y even
//    with drawable content on the first line.
//
// Cleared on every screen/page advance.
// ---------------------------------------------------------------------------
struct PendingSpacing {
	bool line_break;    // mandatory: emit 1 lf if linebegan
	int blank_lines;    // optional spacing lines (>= 0)
	const char *reason; // last queue label (static string)
	bool from_css;      // set by explicit CSS margin
	bool advance_ok;    // CSS added blank lines; cleared by user spacing
	bool suppress_only; // set only by Suppress, not by queue
};

//! style= and class= of one element.
struct SourceAttrs {
	std::string style;
	std::string klass;
};

//! Table being captured until its end tag, when it is laid out.
struct ParsedTable {
	bool in_header_section;
	bool in_caption;
	bool in_row;
	bool in_cell;
	bool cell_is_header;
	bool cell_is_row_header;
	std::string caption_text;
	std::string cell_text;
	std::vector<std::string> header_cells;
	std::vector<std::string> row_cells;
	std::vector<u8> row_header_flags;
	std::vector<std::vector<std::string> > body_rows;
	std::vector<std::vector<u8> > body_row_header_flags;
};

struct Fb2State {
	bool active;
	bool collecting_binary;
	bool binary_too_large;
	bool in_notes_body;
	std::string binary_id;
	std::string binary_data;
	int section_depth;
	int title_depth;
	int title_capture_depth;
	bool section_has_chapter[32];
	std::string title_text;
};

typedef struct parsedata_t parsedata_t;
typedef bool (*parse_page_flush_fn)(parsedata_t *data, void *ctx);

//! The end of the page buffer read as tokens, so that the argument of a token
//! is never taken for a character. Filled by parse_buffer_tail().
struct BufferTail {
	int scanned = 0;     //!< words of buf already read
	u32 last = 0;        //!< last token; 0 when there is none
	u32 content = 0;     //!< last token that is not a colour or size change
	u32 content_before = 0; //!< the one like it before that
	int content_at = -1;
	u32 size = 0;          //!< last size written; 0 = none, the book's
	u32 line_size = 0;     //!< largest one in the last line with text
	bool line_text = false; //!< there is such a line right above or open
	int line_breaks = 0;   //!< newlines written after that line
};

struct parsedata_t {
	//! Open elements, outermost first. The current one is elements[stacksize - 1].
	ElementState elements[PARSE_MAX_OPEN_ELEMENTS];
	u8 stacksize;
	u32 stack_overflow; //! Open elements that did not fit in the stack.
	//! stack_overflow of the outermost hidden one of those; 0 = none.
	u32 overflow_hidden = 0;
	class IStatusReporter *reporter;
	class Text *ts;  //! Text renderer.
	class Book *book;
	class Prefs *prefs;
	int screen;
	parse_pen_t pen;
	u32 buf[PAGEBUFSIZE];
	int buflen;
	//! Text direction of the open paragraph, see book/paragraph_direction.h.
	u8 paragraph_direction = 0;
	bool paragraph_has_text = false;
	bool paragraph_has_ltr_letter = false;
	int paragraph_start = 0; //!< where its marker goes in buf
	//! Forget it (BufferTail()) after changing buf other than by appending.
	mutable BufferTail tail;
	page_search::Events search_events;
	bool pagebuf_overflowed;
	size_t pagebuf_overflow_bytes;
	//! Our total parse position in terms of cooked text.
	int pos;
	bool linebegan;
	//! Consecutive lines that ended in a hyphenation break (limit: 2).
	int hyphen_streak;
	bool preformatted_wrap_enabled;
	bool strip_leading_list_marker;
	bool in_paragraph;
	bool paragraph_has_content;
	//! True while the coalesced text tail of a paragraph is flushed at its end
	//! tag: the fragment being emitted is the paragraph's whole text.
	bool paragraph_text_complete;
	bool paragraph_has_standalone_band_image;
	bool paragraph_has_decorative_band_image;
	bool last_block_was_standalone_band_image;
	bool bold;
	bool italic;
	bool underline;
	u8 underline_style;
	bool overline;
	bool strikethrough;
	bool superscript;
	bool subscript;
	bool mono;
	u32 emitted_color;            // last TEXT_COLOR argument written to the page
	u32 emitted_bg_color;         // last TEXT_BG_COLOR argument written to the page
	bool text_transform_word_start;
	u8 base_font_size_px;
	u8 css_px_baseline; // publisher's body font-size px (default 16 = CSS standard)
	bool coalesce_text_segments;
	// Word processor flow paragraphs: punctuation left over from a split word
	// wraps instead of running past the margin.
	bool keep_punctuation_inside;
	std::string inline_text_tail;
	u8 latin1_advance_cache_next_slot;
	u8 latin1_advance_cache_style[LATIN1_ADVANCE_CACHE_SLOTS];
	u8 latin1_advance_cache_pixel_size[LATIN1_ADVANCE_CACHE_SLOTS];
	u32 latin1_advance_cache_valid[LATIN1_ADVANCE_CACHE_SLOTS][8];
	u8 latin1_advance_cache[LATIN1_ADVANCE_CACHE_SLOTS][256];
	bool deferred_style_sync;
	bool deferred_target_bold;
	bool deferred_target_italic;
	bool deferred_target_underline;
	u8 deferred_target_underline_style;
	bool deferred_target_overline;
	bool deferred_target_strikethrough;
	bool deferred_target_superscript;
	bool deferred_target_subscript;
	bool deferred_target_mono;
	ParsedTable table;
	std::string docpath; //! Current XHTML document path inside EPUB.
	std::string doc_title;   //! Current XHTML <title> text (best chapter label).
	std::string doc_heading; //! Fallback heading text from h1/h2/h3.
	bool doc_heading_complete;
	//! Attributes of the most recently opened element of each kind. The end tag
	//! needs them for the bottom margin.
	SourceAttrs last_p;
	SourceAttrs last_h1;
	SourceAttrs last_h2;
	SourceAttrs last_h; // h3 to h6
	SourceAttrs last_hr;
	SourceAttrs last_body;
	book_xml_css_style_utils::MarginTopResult paragraph_text_indent;
	book_xml_css_style_utils::MarginTopResult div_text_indent;
	book_xml_css_style_utils::MarginTopResult body_text_indent;
	epub_css_class_map::CssClassMap css_class_map;
	int block_margin_left;
	int block_margin_right;
	Fb2State fb2;
	u64 perf_chardata_ms;
	u32 perf_chardata_calls;
	u64 perf_element_ms;
	u32 perf_element_calls;
	u64 perf_flush_ms;
	u32 perf_flush_calls;
	u32 perf_inline_images;
	u32 perf_page_overflows;
	int status;
	int totalbytes;
	int pagecount;
	//! Reusable shaped glyph buffer — avoids per-token heap alloc during
	//! pagination. Passed as `out` to ShapeTextRunBidi/ShapeTextRunUtf8,
	//! which call clear() before filling it.
	std::vector<text_layout_utils::ShapedGlyph> shaped_run;
	//! Reusable codepoint buffer for BiDi analysis inside ShapeTextRunBidi.
	//! Avoids allocating a new vector for every token during pagination.
	std::vector<uint32_t> bidi_cps;
	//! Reusable BiDi run buffer for ShapeTextRunBidi.
	std::vector<text_bidi_utils::BidiRun> bidi_runs;

	PendingSpacing pending;
	bool current_screen_has_drawable_content; // false until text/img/hr drawn
	//! When set, a page whose first screen has content may be held here instead
	//! of appended, so a following full-page image can use its second screen.
	//! NULL keeps every break immediate (non-EPUB callers).
	SpreadCarry *spread_carry;
};

bool iswhitespace(u32 c);

void parse_error(XML_ParserStruct *ps);
void parse_init(parsedata_t *data);
u8 parse_resolve_text_transform(const parsedata_t *data);
bool parse_append_page_byte(parsedata_t *data, u32 c);
bool parse_append_page_byte_soft(parsedata_t *data, u32 c,
                                 parse_page_flush_fn flush_page, void *ctx);
size_t parse_append_page_bytes(parsedata_t *data, const u32 *src, size_t len);
size_t parse_append_page_bytes_soft(parsedata_t *data, const u32 *src,
                                    size_t len,
                                    parse_page_flush_fn flush_page, void *ctx);
bool parse_in(parsedata_t *data, context_t context);
context_t parse_pop(parsedata_t *data);
bool parse_page_buffer_overflowed(const parsedata_t *data);
//! Whether the page buffer is too full for what may still come: a whole line
//! when the pen is not on one, else the rest of the open line.
bool parse_page_buffer_low(const parsedata_t *data, int line_width,
                           int space_advance);
void parse_reset_page_buffer(parsedata_t *data);
//! What was last written to the page buffer. Only words appended since the
//! previous call are read, so asking after every word costs one pass per page.
const BufferTail &parse_buffer_tail(const parsedata_t *data);
void parse_printerror(XML_Parser p);
void parse_push(parsedata_t *data, context_t context);
//! The state of the innermost open element, to read or to set. NULL when there
//! is none, or when it did not fit in the stack: such an element keeps its text
//! and adds no style, and must not be taken for the one it is inside.
ElementState *parse_current_element(parsedata_t *data);
inline const ElementState *parse_current_element(const parsedata_t *data) {
	return parse_current_element(const_cast<parsedata_t *>(data));
}
int parse_current_block_margin_left(const parsedata_t *data);
int parse_current_block_margin_right(const parsedata_t *data);
void parse_set_current_block_margins(parsedata_t *data, int left, int right);
