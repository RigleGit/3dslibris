#pragma once
// Internal support functions for book_xml_parser.cpp, extracted from
// anonymous namespace into a named namespace so they can be shared across
// translation units while remaining invisible to external callers.

#include "parse.h"
#include "book/book_xml_css_style_utils.h"
#include "book/book_xml_flow_emission.h"

class Text;

namespace book_xml_parser_support {

void AppendParsedByte(parsedata_t *p, u32 c);
bool HasVisibleTextContentUtf8(const char *txt, int txtlen);
void QueueDeferredStyleSync(parsedata_t *p, bool want_bold, bool want_italic,
                            bool want_underline, u8 want_underline_style,
                            bool want_overline, bool want_strikethrough,
                            bool want_superscript, bool want_subscript,
                            bool want_mono);
bool ClassListContains(const char *class_attr, const char *needle);
bool AttrNameEquals(const char *name, const char *needle);
void AppendParagraphAlignMarker(parsedata_t *p,
                                book_xml_css_style_utils::TextAlign align);
void RestoreActiveBlockTextAlignMarker(parsedata_t *p);
// Word processor loaders: a body paragraph laid out like an EPUB <p>, for
// justification, hyphenation and paragraph spacing. `style` is its CSS
// ("text-align: center", or ""). The stack below it must be preformatted.
void OpenFlowParagraph(parsedata_t *p, const char *style);
// `has_words` is false for a paragraph holding only pictures or breaks.
void CloseFlowParagraph(parsedata_t *p, bool has_words);
// Right-to-left text goes on preformatted: a flow paragraph would give each
// of its pieces a line, and let plain text after one run off the screen.
void KeepRtlPreformatted(parsedata_t *p, const char *text, size_t len);
// A heading stays preformatted (not justified, not hyphenated) but keeps a
// centred or right alignment from `style`. Returns whether it did: then end it
// with EndPreformattedAlign.
bool AlignPreformatted(parsedata_t *p, const char *style);
void EndPreformattedAlign(parsedata_t *p);
// A forced line break inside a flow paragraph.
void BreakFlowLine(parsedata_t *p);
bool HasActiveStackHiddenStyle(const parsedata_t *p);

#ifdef DSLIBRIS_DEBUG
struct ChardataPerfScope {
  parsedata_t *parsedata;
  u64 t_begin;
  explicit ChardataPerfScope(parsedata_t *p) : parsedata(p), t_begin(osGetTime()) {}
  ~ChardataPerfScope() {
    if (!parsedata) return;
    parsedata->perf_chardata_calls++;
    parsedata->perf_chardata_ms += (u64)(osGetTime() - t_begin);
  }
};
struct ElementPerfScope {
  parsedata_t *parsedata;
  u64 t_begin;
  explicit ElementPerfScope(parsedata_t *p) : parsedata(p), t_begin(osGetTime()) {}
  ~ElementPerfScope() {
    if (!parsedata) return;
    parsedata->perf_element_calls++;
    parsedata->perf_element_ms += (u64)(osGetTime() - t_begin);
  }
};
#else
struct ChardataPerfScope { explicit ChardataPerfScope(parsedata_t *) {} };
struct ElementPerfScope  { explicit ElementPerfScope(parsedata_t *)  {} };
#endif

void linefeed(parsedata_t *p);
bool blankline(parsedata_t *p);
void ApplyClearBreak(parsedata_t *p);
void RestoreParsedInlineLinkMarker(parsedata_t *p);
bool IsCurrentReadingScreenVisuallyEmpty(const parsedata_t *p);
void AdvanceParsedPageOnOverflow(parsedata_t *p, int lh);
void AdvanceParsedScreen(parsedata_t *p);
void ForcePageBreak(parsedata_t *p);
void ForceHardPageBreak(parsedata_t *p);
void QueueBlockSpacingLines(parsedata_t *p, int lines, const char *tag,
                            const char *reason, bool from_css);
void QueueBlockSpacingFromMarginResult(
    parsedata_t *p, const char *tag, const char *reason,
    const book_xml_css_style_utils::MarginTopResult &mtr,
    int line_h, int default_lf);
void FlushPendingBlockSpacingBeforeContent(parsedata_t *p, const char *tag);
FlowEmissionFns MakeFlowEmissionFns();
void ApplyDeferredStyleSync(parsedata_t *p, Text *ts);
void FlushInlineTailAndDeferredStyle(parsedata_t *p, Text *ts);
void QueueFlowedFragmentRaw(parsedata_t *p, const XML_Char *txt, int txtlen);

bool XmlNameEquals(const char *name, const char *needle);

bool IsBlockLevelElement(const char *el);
bool BehavesAsBlock(const char *el,
                    const epub_css_class_map::CssClassMargins &elem_css);
bool IsFigureContainerElement(const char *el, const char *class_attr);
void FlushInlineTailBeforeElementStart(parsedata_t *p, Text *ts,
                                       const char *el);
void FlushInlineTailBeforeElementEnd(parsedata_t *p, Text *ts, const char *el);
void SetCurrentStackHidden(parsedata_t *p, bool hidden);

} // namespace book_xml_parser_support
