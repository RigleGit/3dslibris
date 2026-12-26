/*
    3dslibris - docx_loader.cpp

    DOCX (WordprocessingML) reflowable text loader, modelled on odt_loader.

    - The main part is named by _rels/.rels, and the styles, notes and pictures
      by each part's own relationships; Word's usual names are the fallback.
    - word/styles.xml is parsed first (small, bounded) to resolve paragraph
      style ids to canonical names / outline levels, so localized style ids
      ("Titre1") still become chapters.
    - word/document.xml is streamed through expat straight from the zip entry
      in fixed-size chunks; it is never held in memory as a whole.
    - Body paragraphs are laid out like EPUB paragraphs (alignment from w:jc,
      hyphenation, the reader's paragraph spacing); headings and table rows are
      preformatted (like the rest of ODT). Run formatting (bold,
      italic, underline, strike, super/subscript) is resolved from w:rPr, the
      run's character style and the paragraph style and emitted as the same
      inline style tokens EPUB/FB2 produce.
    - Footnotes and endnotes become a trailing "Notes" section; each reference
      in the body is an inline link to its note and the note links back.
    - word/numbering.xml (small, bounded) gives list paragraphs their numbers
      and bullets; without it they get a plain "- ".
    - Embedded JPEG/PNG pictures (w:drawing / w:pict) go through the shared
      inline image path; other picture types are skipped silently.
*/

#include "formats/docx/docx_loader.h"
#include "formats/docx/docx_numbering.h"

#include <ctype.h>
#include <map>
#include <memory>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include "book/book_parse_deps.h"
#include "book/book_xml.h"
#include "book/book_xml_anchor_handler.h"
#include "book/book_xml_css_resolver.h"
#include "book/book_xml_image_handler.h"
#include "book/book_xml_parser_support.h"
#include "book/epub_css_class_map.h"
#include "book/heading_layout.h"
#include "book/page.h"
#include "formats/common/book_error.h"
#include "formats/common/xml_parse_utils.h"
#include "minizip/unzip.h"
#include "parse.h"
#include "shared/open_cancel_poll.h"
#include "shared/string_utils.h"
#include "shared/text_render_layout_utils.h"
#include "ui/text.h"
#include "shared/zip_buffered_open.h"

namespace {

static const unsigned long kDocxDocumentMaxBytes = 24ul * 1024ul * 1024ul;
static const unsigned long kDocxStylesMaxBytes = 2ul * 1024ul * 1024ul;
static const size_t kDocxStyleCountMax = 4096;
static const size_t kDocxStyleStringMax = 128;
static const unsigned long kDocxRelsMaxBytes = 1ul * 1024ul * 1024ul;
static const unsigned long kDocxNotesMaxBytes = 8ul * 1024ul * 1024ul;
static const size_t kDocxRelCountMax = 4096;
static const size_t kDocxRelTargetMax = 256;
static const size_t kDocxNoteCountMax = 4096;
static const size_t kDocxNoteIdMax = 32;
// Base of the internal links, whatever the main part is called.
static const char kDocxDocPath[] = "word/document.xml";
static const size_t kDocxTextRunMax = 1024 * 1024;
static const size_t kDocxChunkBytes = 16 * 1024;
// Text boxes and their pictures wait for the end of the paragraph holding them.
static const size_t kDocxBoxItemMax = 256;
static const size_t kDocxBoxTextMax = 32 * 1024;
static const int kDocxTableDepthMax = 8; // deeper tables get no separators
static const int kDocxTableCellMax = 64;  // most columns Word allows is 63
static const long long kDocxEmuPerPx = 9525;
static const int kDocxPictureWidthMax = 4096; // wider than any screen
static const unsigned long kDocxNumberingMaxBytes = 4ul * 1024ul * 1024ul;
static const int kDocxListIndentMax = 4; // levels of nesting shown
static const int kDocxMaxHeadingLevel = 6; // 0-based, same cap as ODT (7 levels)

static const char *XmlLocalName(const char *name) {
  if (!name)
    return "";
  const char *colon = strrchr(name, ':');
  return colon ? (colon + 1) : name;
}

// Value of attribute `local` (matched on its local name, so "w:val" and "val"
// both match), or NULL.
static const char *XmlAttr(const char **attr, const char *local) {
  for (int i = 0; attr && attr[i]; i += 2) {
    if (!strcmp(XmlLocalName(attr[i]), local))
      return attr[i + 1] ? attr[i + 1] : "";
  }
  return NULL;
}

static bool EqualsNoCase(const char *a, const char *b) {
  while (*a && *b) {
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
      return false;
    a++;
    b++;
  }
  return *a == *b;
}

// "heading 1" / "Heading1" -> 1..9, "title" -> 1, otherwise 0.
static int HeadingNumberFromName(const char *name) {
  if (!name)
    return 0;
  if (EqualsNoCase(name, "title"))
    return 1;
  if (strlen(name) < 8 || !EqualsNoCase(std::string(name, 7).c_str(), "heading"))
    return 0;
  const char *rest = name + 7;
  while (*rest == ' ')
    rest++;
  if (*rest < '1' || *rest > '9' || rest[1] != '\0')
    return 0;
  return *rest - '0';
}

static int InheritedHeadingNumber(const char *name, int hop) {
  if (hop > 0 && EqualsNoCase(name, "title"))
    return 0;
  return HeadingNumberFromName(name);
}

static int ClampLevel(int level) {
  if (level < 0)
    return 0;
  if (level > kDocxMaxHeadingLevel)
    return kDocxMaxHeadingLevel;
  return level;
}

static bool AddChapterAtPageIfUnique(Book *book, u16 page,
                                     const std::string &title, u8 level) {
  if (!book)
    return false;
  std::string clean = Trim(title);
  if (clean.empty())
    return false;
  const std::vector<ChapterEntry> &chapters = book->GetChapters();
  for (size_t i = 0; i < chapters.size(); i++) {
    const ChapterEntry &entry = chapters[i];
    if (entry.page == page && entry.level == level && entry.title == clean)
      return false;
  }
  book->AddChapter(page, clean, level);
  return true;
}

static void SetNonEpubTocConfidence(Book *book, bool strong) {
  if (!book)
    return;
  size_t n = book->GetChapters().size();
  if (n == 0) {
    book->ClearTocConfidence();
    return;
  }
  u16 count = (n > 65535) ? 65535 : (u16)n;
  if (strong)
    book->SetTocConfidence(TOC_QUALITY_STRONG, count, 0, 0);
  else
    book->SetTocConfidence(TOC_QUALITY_HEURISTIC, 0, count, 0);
}

static void FinalizePlainPage(parsedata_t *p) {
  if (!p || !p->book)
    return;
  if (p->buflen > 0 || p->book->GetPageCount() == 0) {
    Page *page = p->book->AppendPage();
    page->SetBuffer(p->buf, p->buflen);
    page->SetSearchEvents(p->search_events);
  }
}

// ---------------------------------------------------------------------------
// word/styles.xml

// Run formatting, tri-state: -1 unset (inherit), 0 off, 1 on.
struct RunProps {
  signed char bold, italic, underline, strike, sup, sub, hidden;
  RunProps()
      : bold(-1), italic(-1), underline(-1), strike(-1), sup(-1), sub(-1),
        hidden(-1) {}
};

static void OverlayProps(RunProps *dst, const RunProps &src) {
  if (src.bold >= 0) dst->bold = src.bold;
  if (src.italic >= 0) dst->italic = src.italic;
  if (src.underline >= 0) dst->underline = src.underline;
  if (src.strike >= 0) dst->strike = src.strike;
  if (src.sup >= 0) dst->sup = src.sup;
  if (src.sub >= 0) dst->sub = src.sub;
  if (src.hidden >= 0) dst->hidden = src.hidden;
}

// <w:b/> is on, w:val "0"/"false"/"off" turns it off.
static signed char OnOffValue(const char *val) {
  if (!val)
    return 1;
  if (!strcmp(val, "0") || !strcmp(val, "false") || !strcmp(val, "off"))
    return 0;
  return 1;
}

// One child element of a w:rPr (run properties).
static void ApplyRprElement(const char *local, const char **attr,
                            RunProps *rp) {
  const char *val = XmlAttr(attr, "val");
  if (!strcmp(local, "b")) {
    rp->bold = OnOffValue(val);
  } else if (!strcmp(local, "i")) {
    rp->italic = OnOffValue(val);
  } else if (!strcmp(local, "u")) {
    rp->underline = (val && !strcmp(val, "none")) ? 0 : OnOffValue(val);
  } else if (!strcmp(local, "strike") || !strcmp(local, "dstrike")) {
    rp->strike = OnOffValue(val);
  } else if (!strcmp(local, "vanish")) {
    rp->hidden = OnOffValue(val);
  } else if (!strcmp(local, "vertAlign") && val) {
    if (!strcmp(val, "superscript")) {
      rp->sup = 1;
      rp->sub = 0;
    } else if (!strcmp(val, "subscript")) {
      rp->sup = 0;
      rp->sub = 1;
    } else if (!strcmp(val, "baseline")) {
      rp->sup = 0;
      rp->sub = 0;
    }
  }
}

// w:jc; start and end swap sides in a right-to-left paragraph.
enum Jc { kJcLeft, kJcRight, kJcStart, kJcEnd, kJcCenter, kJcJustify };

static signed char JcValue(const char *val) {
  if (!val)
    return -1;
  if (!strcmp(val, "both") || !strcmp(val, "distribute") ||
      !strcmp(val, "thaiDistribute") || strstr(val, "Kashida"))
    return kJcJustify;
  if (!strcmp(val, "center"))
    return kJcCenter;
  if (!strcmp(val, "left"))
    return kJcLeft;
  if (!strcmp(val, "right"))
    return kJcRight;
  if (!strcmp(val, "start"))
    return kJcStart;
  if (!strcmp(val, "end"))
    return kJcEnd;
  return -1;
}

struct StyleInfo {
  std::string name;
  std::string based_on;
  int outline; // -1 when absent, 9 = body text
  signed char page_break_before; // -1 unset
  int num_id, ilvl;              // w:numPr, -1 unset
  RunProps rpr;
  signed char jc, bidi; // -1 unset
  std::string lang;     // w:lang w:val
  StyleInfo()
      : outline(-1), page_break_before(-1), num_id(-1), ilvl(-1), jc(-1),
        bidi(-1) {}
};

typedef std::map<std::string, StyleInfo> StyleMap;

struct StylesState {
  StyleMap *styles;
  int depth;
  int style_depth;
  bool in_style_ppr;
  bool in_style_rpr;
  std::string current_id;
  StyleInfo current;
  bool in_defaults; // w:docDefaults
  StyleInfo *defaults;
  std::string *default_style; // the paragraph style used without w:pStyle
};

// What both a style and w:docDefaults can say about a paragraph.
static void ApplyParagraphSetting(const char *local, const char **attr,
                                  bool in_ppr, bool in_rpr, StyleInfo *out) {
  const char *val = XmlAttr(attr, "val");
  if (in_ppr && !strcmp(local, "jc"))
    out->jc = JcValue(val);
  else if (in_ppr && !strcmp(local, "bidi"))
    out->bidi = OnOffValue(val);
  else if (in_rpr && !strcmp(local, "lang") && val &&
           strlen(val) <= kDocxStyleStringMax)
    out->lang = val;
}

static void styles_start(void *userdata, const char *el, const char **attr) {
  StylesState *s = (StylesState *)userdata;
  s->depth++;
  const char *local = XmlLocalName(el);
  if (!strcmp(local, "docDefaults")) {
    s->in_defaults = true;
    return;
  }
  if (s->in_defaults) {
    if (!strcmp(local, "pPr"))
      s->in_style_ppr = true;
    else if (!strcmp(local, "rPr") && !s->in_style_ppr)
      s->in_style_rpr = true;
    else
      ApplyParagraphSetting(local, attr, s->in_style_ppr, s->in_style_rpr,
                            s->defaults);
    return;
  }
  if (!strcmp(local, "style")) {
    const char *type = XmlAttr(attr, "type");
    const char *id = XmlAttr(attr, "styleId");
    s->style_depth = 0;
    s->current_id.clear();
    s->current = StyleInfo();
    if (id && (!type || !strcmp(type, "paragraph") ||
               !strcmp(type, "character")) &&
        strlen(id) <= kDocxStyleStringMax) {
      s->current_id = id;
      s->style_depth = s->depth;
      const char *is_default = XmlAttr(attr, "default");
      if (type && !strcmp(type, "paragraph") && is_default &&
          OnOffValue(is_default) == 1)
        *s->default_style = id;
    }
    return;
  }
  if (!s->style_depth)
    return;
  const char *val = XmlAttr(attr, "val");
  if (!strcmp(local, "name") && val && strlen(val) <= kDocxStyleStringMax) {
    s->current.name = val;
  } else if (!strcmp(local, "basedOn") && val &&
             strlen(val) <= kDocxStyleStringMax) {
    s->current.based_on = val;
  } else if (!strcmp(local, "pPr")) {
    s->in_style_ppr = true;
  } else if (!strcmp(local, "rPr") && !s->in_style_ppr) {
    s->in_style_rpr = true; // pPr/rPr formats the paragraph mark, not runs
  } else if (s->in_style_rpr) {
    ApplyRprElement(local, attr, &s->current.rpr);
    ApplyParagraphSetting(local, attr, false, true, &s->current);
  } else if (!strcmp(local, "outlineLvl") && s->in_style_ppr && val) {
    int level = atoi(val);
    s->current.outline = (level >= 0 && level <= 9) ? level : -1;
  } else if (!strcmp(local, "pageBreakBefore") && s->in_style_ppr) {
    s->current.page_break_before = OnOffValue(val);
  } else if (!strcmp(local, "numId") && s->in_style_ppr) {
    s->current.num_id = docx_numbering::ParseId(val);
  } else if (!strcmp(local, "ilvl") && s->in_style_ppr) {
    s->current.ilvl = docx_numbering::ParseId(val);
  } else {
    ApplyParagraphSetting(local, attr, s->in_style_ppr, false, &s->current);
  }
}

static void styles_end(void *userdata, const char *el) {
  StylesState *s = (StylesState *)userdata;
  const char *local = XmlLocalName(el);
  if (!strcmp(local, "pPr"))
    s->in_style_ppr = false;
  if (!strcmp(local, "rPr"))
    s->in_style_rpr = false;
  if (!strcmp(local, "docDefaults"))
    s->in_defaults = false;
  if (s->style_depth && s->depth == s->style_depth && !strcmp(local, "style")) {
    if (!s->current_id.empty() && s->styles->size() < kDocxStyleCountMax)
      (*s->styles)[s->current_id] = s->current;
    s->style_depth = 0;
    s->in_style_ppr = false;
    s->in_style_rpr = false;
  }
  s->depth--;
}

// Heading level (0-based) for a paragraph style id, or -1. Follows basedOn
// chains so custom styles derived from a heading stay headings. Outline level 9
// is Word's "body text" and ends the walk; "Title" counts only on the style
// itself (subtitles are often based on it).
static int StyleHeadingLevel(const StyleMap &styles, const std::string &id) {
  std::string cur = id;
  for (int hop = 0; hop < 8 && !cur.empty(); hop++) {
    StyleMap::const_iterator it = styles.find(cur);
    if (it == styles.end()) {
      int n = InheritedHeadingNumber(cur.c_str(), hop);
      return n > 0 ? ClampLevel(n - 1) : -1;
    }
    if (it->second.outline == 9)
      return -1;
    int n = InheritedHeadingNumber(it->second.name.c_str(), hop);
    if (n == 0)
      n = InheritedHeadingNumber(cur.c_str(), hop);
    if (n > 0)
      return ClampLevel(n - 1);
    if (it->second.outline >= 0)
      return ClampLevel(it->second.outline);
    cur = it->second.based_on;
  }
  return -1;
}

// The nearest style in the chain that says anything decides.
static bool StylePageBreakBefore(const StyleMap &styles, const std::string &id) {
  std::string cur = id;
  for (int hop = 0; hop < 8 && !cur.empty(); hop++) {
    StyleMap::const_iterator it = styles.find(cur);
    if (it == styles.end())
      break;
    if (it->second.page_break_before >= 0)
      return it->second.page_break_before == 1;
    cur = it->second.based_on;
  }
  return false;
}

// Run properties a style contributes, following its basedOn chain (the base
// style first so the derived style overrides it).
static RunProps StyleRunProps(const StyleMap &styles, const std::string &id) {
  RunProps out;
  if (id.empty())
    return out;
  const StyleInfo *chain[8];
  int n = 0;
  std::string cur = id;
  while (n < 8 && !cur.empty()) {
    StyleMap::const_iterator it = styles.find(cur);
    if (it == styles.end())
      break;
    chain[n++] = &it->second;
    cur = it->second.based_on;
  }
  while (n > 0)
    OverlayProps(&out, chain[--n]->rpr);
  return out;
}

// ---------------------------------------------------------------------------
// word/document.xml

// A picture reference and the width the document gives it, 0 when it gives none.
struct PictureRef {
  std::string rid;
  int width;
};

// A paragraph of a text box, or (rid set) a picture.
struct BoxItem {
  std::string text;
  PictureRef picture;
};

// The open row of a table: cells begun, and cells already on its line.
struct TableRow {
  int cells;
  int written;
};

struct DocxState {
  parsedata_t *parsedata;
  Book *book;
  const StyleMap *styles;
  const StyleInfo *defaults; // w:docDefaults
  const std::string *default_style;
  const std::map<std::string, std::string> *images; // rId -> image target
  bool images_enabled;
  int skip_depth;
  bool in_body;
  int table_depth;
  std::vector<TableRow> rows; // one per open table, up to kDocxTableDepthMax
  bool cell_break_owed;       // a cell's line not yet ended
  // paragraph
  bool in_p;
  bool in_ppr;
  std::string style_id;
  int outline;
  signed char page_break_before; // direct formatting, -1 unset
  bool section_end;     // this paragraph carries the sectPr of a section
  bool section_pending; // a section ended before the next content
  bool numbered;              // direct w:numPr, for packages without numbering
  int num_id, ilvl;           // direct w:numPr, -1 unset
  bool mark_deleted;          // the paragraph mark is a tracked deletion
  std::string marker;         // list marker still to be written
  bool marker_bullet;
  int marker_level;
  docx_numbering::Numbering *numbering;
  bool has_text;
  bool has_words;
  u16 para_page;
  std::string heading_text;
  signed char jc, bidi; // direct formatting, -1 unset
  bool flow;            // open as a flow paragraph (body, not a heading)
  bool heading_aligned; // a centred or right-aligned heading
  // run
  bool in_r;
  bool in_rpr;
  bool run_dirty;
  bool para_props_ready;
  std::string rstyle;
  RunProps para_props;
  RunProps run_direct;
  RunProps run_eff;
  // w:t
  bool in_t;
  bool t_preserve;
  std::string t_buf;
  bool pending_space;
  bool last_ws; // the last emitted character is whitespace (or nothing yet)
  std::string out;
  // w:drawing / w:pict; text boxes nest them.
  int drawing_depth;
  int txbx_depth;
  int extent_width; // of the drawing or shape being read, CSS px
  std::vector<PictureRef> drawing_embeds; // pictures outside any text box
  std::vector<BoxItem> box;
  std::string box_text; // text box paragraph being read
  size_t box_bytes;
  // footnotes and endnotes
  std::map<std::string, int> note_numbers; // "f<id>" / "e<id>" -> displayed number
  int foot_count;
  int end_count;
  bool notes_mode;
  bool notes_endnotes;
  bool notes_heading_done;
  bool note_active;
  bool label_pending;
  std::string note_id;
  int note_number;

  DocxState()
      : parsedata(NULL), book(NULL), styles(NULL), defaults(NULL),
        default_style(NULL), images(NULL),
        images_enabled(false), skip_depth(0), in_body(false), table_depth(0),
        cell_break_owed(false), in_p(false), in_ppr(false), outline(-1),
        page_break_before(-1), section_end(false), section_pending(false),
        numbered(false), num_id(-1), ilvl(-1), mark_deleted(false),
        marker_bullet(false), marker_level(0), numbering(NULL), has_text(false), has_words(false), para_page(0),
        jc(-1), bidi(-1), flow(false), heading_aligned(false),
        in_r(false), in_rpr(false), run_dirty(true), para_props_ready(false),
        in_t(false), t_preserve(false), pending_space(false), last_ws(true),
        drawing_depth(0), txbx_depth(0), extent_width(0), box_bytes(0),
        foot_count(0), end_count(0), notes_mode(false),
        notes_endnotes(false), notes_heading_done(false), note_active(false),
        label_pending(false), note_number(0) {}

  // Back to a clean slate between the body and each notes part.
  void ResetPartState() {
    skip_depth = 0;
    in_body = false;
    table_depth = 0;
    rows.clear();
    cell_break_owed = false;
    in_p = in_ppr = false;
    section_end = section_pending = false;
    in_r = in_rpr = false;
    in_t = false;
    drawing_depth = txbx_depth = 0;
    drawing_embeds.clear();
    box.clear();
    box_text.clear();
    box_bytes = 0;
    note_active = false;
    label_pending = false;
    pending_space = false;
    last_ws = true;
    t_buf.clear();
    if (numbering)
      numbering->ResetCounters();
  }
};

static bool DocxIsSkippedSubtree(const char *local) {
  return !strcmp(local, "del") || !strcmp(local, "delText") ||
         !strcmp(local, "moveFrom") || !strcmp(local, "instrText") ||
         !strcmp(local, "object") || !strcmp(local, "oMath") ||
         !strcmp(local, "oMathPara") || !strcmp(local, "pPrChange") ||
         !strcmp(local, "rPrChange") || !strcmp(local, "sectPrChange") ||
         !strcmp(local, "tblPrChange") || !strcmp(local, "Fallback");
}

static void DocxEmitRaw(DocxState *s, const char *txt, int len) {
  if (!s || !s->parsedata || !txt || len <= 0)
    return;
  xml::book::chardata(s->parsedata, txt, len);
  const unsigned char last = (unsigned char)txt[len - 1];
  s->last_ws = last == ' ' || last == '\n' || last == '\r' || last == '\t';
}

static void DocxFlush(DocxState *s) {
  parsedata_t *p = s->parsedata;
  if (p && p->ts)
    book_xml_parser_support::FlushInlineTailAndDeferredStyle(p, p->ts);
}

// Move the text style to the requested set, emitting only the changed tokens.
static void DocxApplyStyle(DocxState *s, bool bold, bool italic,
                           bool underline, bool strike, bool sup, bool sub) {
  parsedata_t *p = s->parsedata;
  if (!p || !p->ts)
    return;
  if (p->bold == bold && p->italic == italic && p->underline == underline &&
      p->strikethrough == strike && p->superscript == sup &&
      p->subscript == sub)
    return;
  DocxFlush(s);
  book_xml_parser_support::QueueDeferredStyleSync(
      p, bold, italic, underline, UNDERLINE_STYLE_SOLID, p->overline, strike,
      sup, sub, p->mono);
  book_xml_parser_support::ApplyDeferredStyleSync(p, p->ts);
}

// Resolve and apply the current run's formatting. False when the run is hidden
// (w:vanish), in which case none of its content is emitted.
static bool DocxPrepareRun(DocxState *s) {
  if (s->run_dirty) {
    s->run_dirty = false;
    if (!s->para_props_ready) {
      s->para_props_ready = true;
      s->para_props = StyleRunProps(*s->styles, s->style_id);
    }
    RunProps eff = s->para_props;
    OverlayProps(&eff, StyleRunProps(*s->styles, s->rstyle));
    OverlayProps(&eff, s->run_direct);
    s->run_eff = eff;
  }
  const RunProps &r = s->run_eff;
  if (r.hidden == 1)
    return false;
  DocxApplyStyle(s, r.bold == 1, r.italic == 1, r.underline == 1,
                 r.strike == 1, r.sup == 1, r.sub == 1);
  return true;
}

static void DocxEmitChardata(parsedata_t *p, const char *txt, int len) {
  xml::book::chardata(p, txt, len);
}

static void DocxLinefeed(parsedata_t *p) { book_xml_parser_support::linefeed(p); }

// Emit `text` as an inline link to `href` and register `anchor` (a key the
// reader resolves with FindChapterAnchorPage) at the page the text lands on.
static void DocxEmitLink(DocxState *s, const std::string &href,
                         const std::string &text, const std::string &anchor,
                         bool note_ref = false) {
  parsedata_t *p = s->parsedata;
  if (!p || !p->ts || !s->book)
    return;
  DocxFlush(s);
  // Note references carry type="note" so the reader opens them as a popup.
  const char *attr[5] = {"href", href.c_str(), note_ref ? "type" : NULL,
                         "note", NULL};
  HandleAnchorStart(p, attr);
  DocxEmitRaw(s, text.c_str(), (int)text.size());
  DocxFlush(s);
  AnchorHandlerFns fns;
  fns.linefeed = DocxLinefeed;
  HandleAnchorEnd(p, fns);
  parse_pop(p);
  s->book->SetChapterAnchorPage(std::string(kDocxDocPath) + anchor,
                                s->book->GetPageCount());
}

static std::string NoteLabel(bool endnote, int number) {
  char buf[32];
  snprintf(buf, sizeof(buf), endnote ? "[e%d]" : "[%d]", number);
  return buf;
}

// "#fn<id>" is a note, "#fnref<id>" the place that cites it.
static std::string NoteHref(bool endnote, const std::string &id, bool ref) {
  return std::string(endnote ? "#en" : "#fn") + (ref ? "ref" : "") + id;
}

// The number at the start of a note: a link back to its reference, and the
// anchor the reference points to.
static void DocxEmitNoteLabel(DocxState *s) {
  const std::string label = NoteLabel(s->notes_endnotes, s->note_number);
  // The link target is the back reference; the anchor registered here is the
  // note itself.
  DocxEmitLink(s, NoteHref(s->notes_endnotes, s->note_id, true),
               label, NoteHref(s->notes_endnotes, s->note_id, false));
  DocxEmitRaw(s, " ", 1);
}

static void DocxPageBreak(DocxState *s) {
  parsedata_t *p = s->parsedata;
  if (!p || !p->ts)
    return;
  s->pending_space = false;
  s->last_ws = true;
  book_xml_parser_support::FlushInlineTailAndDeferredStyle(p, p->ts);
  book_xml_parser_support::ForceHardPageBreak(p);
  s->cell_break_owed = false;
  // A paragraph with nothing shown yet starts on the new page.
  if (s->in_p && !s->has_text && s->book)
    s->para_page = s->book->GetPageCount();
}

// Heading level (0-based) of the open paragraph, or -1.
static int DocxHeadingLevel(const DocxState *s) {
  if (s->outline == 9)
    return -1;
  if (s->outline >= 0 && s->outline < 9)
    return ClampLevel(s->outline);
  return s->style_id.empty() ? -1 : StyleHeadingLevel(*s->styles, s->style_id);
}

// Breaks and tabs separate words in a chapter title too.
static void DocxHeadingSpace(DocxState *s) {
  if (!s->heading_text.empty() &&
      s->heading_text[s->heading_text.size() - 1] != ' ')
    s->heading_text.push_back(' ');
}

// The nearest that says anything decides: the paragraph, its style chain (the
// default style's when it names none), then w:docDefaults.
static int DocxSetting(const DocxState *s, signed char direct,
                       signed char StyleInfo::*field) {
  if (direct >= 0)
    return direct;
  std::string cur = s->style_id.empty() ? *s->default_style : s->style_id;
  for (int hop = 0; hop < 8 && !cur.empty(); hop++) {
    StyleMap::const_iterator it = s->styles->find(cur);
    if (it == s->styles->end())
      break;
    if (it->second.*field >= 0)
      return it->second.*field;
    cur = it->second.based_on;
  }
  return s->defaults->*field;
}

// CSS for the open paragraph's alignment, "" when Word says nothing.
static const char *DocxAlignStyle(const DocxState *s) {
  int jc = DocxSetting(s, s->jc, &StyleInfo::jc);
  if (jc == kJcStart || jc == kJcEnd) {
    const bool rtl = DocxSetting(s, s->bidi, &StyleInfo::bidi) == 1;
    jc = (jc == kJcStart) != rtl ? kJcLeft : kJcRight;
  }
  switch (jc) {
  case kJcLeft:
    return "text-align: left";
  case kJcRight:
    return "text-align: right";
  case kJcCenter:
    return "text-align: center";
  case kJcJustify:
    return "text-align: justify";
  default:
    return "";
  }
}

// Headings stay preformatted, neither justified nor hyphenated, but keep a
// centred or right alignment. It is noted at the bottom of the stack so that
// a new page restores it.
static void DocxHeadingAlign(DocxState *s) {
  using book_xml_css_style_utils::TextAlign;
  const char *css = DocxAlignStyle(s);
  const bool center = !strcmp(css, "text-align: center");
  if (!center && strcmp(css, "text-align: right"))
    return;
  parsedata_t *p = s->parsedata;
  const TextAlign align = center ? TextAlign::Center : TextAlign::Right;
  DocxFlush(s);
  p->block_text_align_stack[0] = true;
  p->block_text_align_value_stack[0] = (u8)align;
  book_xml_parser_support::AppendParagraphAlignMarker(p, align);
  s->heading_aligned = true;
}

static void DocxBreakLine(DocxState *s) {
  if (s->flow) {
    book_xml_parser_support::BreakFlowLine(s->parsedata);
    s->last_ws = true;
  } else {
    DocxEmitRaw(s, "\n", 1);
  }
}

// Flow text collapses a tab to one space: no-break spaces keep its width.
static void DocxEmitTab(DocxState *s) {
  if (s->flow) {
    DocxEmitRaw(s, "\xc2\xa0\xc2\xa0\xc2\xa0\xc2\xa0", 8);
    s->last_ws = true;
  } else {
    DocxEmitRaw(s, "\t", 1);
  }
}

// A heading with no room for text below it moves to the next screen, as in
// Markdown.
static void DocxKeepHeadingWithNext(DocxState *s, int level) {
  parsedata_t *p = s->parsedata;
  if (!p || !p->ts || !s->book || level < 0 || level > 2)
    return;
  DocxFlush(s); // the pen must include everything queued
  const text_render_layout_utils::ReadingScreenMetrics metrics =
      text_render_layout_utils::ResolveReadingScreenMetricsForOrientation(
          s->book->GetOrientation(), p->screen, p->ts->margin.bottom,
          text_render_layout_utils::ResolveCompactReadingBottomMargin(
              p->ts->margin.bottom));
  heading_layout::KeepWithNextRequest req{};
  req.pen_y = p->pen.y;
  req.screen_height = metrics.max_height;
  req.bottom_margin = metrics.bottom_margin;
  req.line_height = p->ts->GetHeight();
  req.linespacing = p->ts->linespacing;
  req.heading_level = level + 1;
  if (!p->linebegan &&
      heading_layout::ShouldAdvanceHeadingForKeepWithNext(req)) {
    book_xml_parser_support::AdvanceParsedScreen(p);
    s->para_page = s->book->GetPageCount();
  }
}

// The row of the innermost open table, or NULL past the tracked depth.
static TableRow *DocxRow(DocxState *s) {
  return (s->table_depth > 0 && (int)s->rows.size() == s->table_depth)
             ? &s->rows.back()
             : NULL;
}

// A row is one line, "a | b | c", with "-" for an empty cell. Separators are
// written when a later cell shows something, so an empty row or a single cell
// (layout tables) gets none; a cell's further paragraphs keep their own lines.
static void DocxStartCellContent(DocxState *s) {
  if (s->table_depth == 0 || !s->parsedata)
    return;
  DocxFlush(s);
  // The paragraph before may still owe its spacing.
  book_xml_parser_support::FlushPendingBlockSpacingBeforeContent(s->parsedata,
                                                                 "p");
  const bool at_line_start = !s->parsedata->linebegan; // after a block picture
  std::string sep;
  bool same_line = false;
  for (size_t r = 0; r < s->rows.size(); r++) {
    TableRow &row = s->rows[r];
    if (row.written >= row.cells)
      continue;
    if (sep.empty() && row.written > 0)
      same_line = true;
    for (int i = row.written; i < row.cells; i++) {
      if (i > 0 && !(at_line_start && i == row.written))
        sep += " | ";
      if (i + 1 < row.cells)
        sep += "-";
    }
    row.written = row.cells;
  }
  if (s->cell_break_owed && !same_line)
    DocxEmitRaw(s, "\n", 1);
  s->cell_break_owed = false;
  if (!sep.empty())
    DocxEmitRaw(s, sep.c_str(), (int)sep.size());
}

static void DocxEndRow(DocxState *s) {
  TableRow *row = DocxRow(s);
  if (!row || row->written == 0)
    return;
  std::string rest;
  for (int i = row->written; i < row->cells; i++)
    rest += " | -";
  if (!rest.empty())
    DocxEmitRaw(s, rest.c_str(), (int)rest.size());
  s->cell_break_owed = true;
}

// Counts the open paragraph in its list and keeps its marker. numId and ilvl
// come from the paragraph, else its style chain, else a list level naming one
// of those styles; numId 0 takes it out of the list.
static void DocxResolveMarker(DocxState *s) {
  s->marker.clear();
  if (s->mark_deleted)
    return;
  if (!s->numbering || s->numbering->Empty()) {
    if (s->numbered) {
      s->marker = "-";
      s->marker_bullet = true;
      s->marker_level = 0;
    }
    return;
  }
  int num_id = s->num_id, level = s->ilvl;
  std::string id = s->style_id;
  for (int hop = 0; hop < 8 && !id.empty(); hop++) {
    StyleMap::const_iterator it = s->styles->find(id);
    if (it == s->styles->end())
      break;
    if (num_id < 0)
      num_id = it->second.num_id;
    if (level < 0)
      level = it->second.ilvl;
    id = it->second.based_on;
  }
  id = s->style_id;
  for (int hop = 0; hop < 8 && !id.empty(); hop++) {
    int linked_id = 0, linked = -1;
    if (num_id < 0) {
      if (s->numbering->FindStyleLink(id, &linked_id, &linked))
        num_id = linked_id;
    } else if (level < 0) {
      linked = s->numbering->LinkedLevel(num_id, id);
    }
    if (level < 0)
      level = linked;
    StyleMap::const_iterator it = s->styles->find(id);
    if (it == s->styles->end())
      break;
    id = it->second.based_on;
  }
  if (num_id <= 0)
    return;
  s->marker_level = level < 0 ? 0 : level;
  s->marker =
      s->numbering->Advance(num_id, s->marker_level, &s->marker_bullet);
}

// The marker, indented by its nesting when it starts the line. It takes the
// paragraph style's weight, not that of the first word.
static void DocxEmitMarker(DocxState *s, bool heading) {
  DocxFlush(s);
  std::string out;
  if (!s->flow && !heading && !s->parsedata->linebegan)
    out.append(2 * (s->marker_level < kDocxListIndentMax ? s->marker_level
                                                         : kDocxListIndentMax),
               ' ');
  out += s->marker;
  out.push_back(' ');
  const RunProps r = StyleRunProps(*s->styles, s->style_id);
  DocxApplyStyle(s, r.bold == 1, r.italic == 1, false, false, false, false);
  DocxEmitRaw(s, out.c_str(), (int)out.size());
  if (heading)
    s->heading_text = s->marker + " ";
  DocxPrepareRun(s);
}

// Content is about to be emitted: write the note label and list marker once
// per paragraph.
static void DocxBeginContent(DocxState *s) {
  if (s->has_text)
    return;
  // A heading that opens a section starts a page. Whether the section itself
  // does is only stored at its end, so running text never breaks.
  if (s->section_pending) {
    s->section_pending = false;
    if (s->table_depth == 0 && DocxHeadingLevel(s) >= 0)
      DocxPageBreak(s);
  }
  s->has_text = true;
  if (s->table_depth == 0) {
    parsedata_t *p = s->parsedata;
    const int level = DocxHeadingLevel(s);
    DocxFlush(s);
    if (level < 0) {
      book_xml_parser_support::OpenFlowParagraph(p, DocxAlignStyle(s));
      s->flow = true;
    }
    // Before the heading checks and the page number are read.
    book_xml_parser_support::FlushPendingBlockSpacingBeforeContent(p, "p");
    if (s->book)
      s->para_page = s->book->GetPageCount();
    DocxKeepHeadingWithNext(s, level);
    if (level >= 0)
      DocxHeadingAlign(s);
    // Nested list levels are indented, at most kDocxListIndentMax of them.
    if (s->flow && !s->marker.empty() && s->marker_level > 0) {
      const int levels = s->marker_level < kDocxListIndentMax
                             ? s->marker_level
                             : kDocxListIndentMax;
      parse_set_current_block_margins(p, levels * 2 * p->ts->GetAdvance(' '),
                                      0);
    }
  }
  DocxStartCellContent(s);
  if (s->label_pending) {
    s->label_pending = false;
    DocxEmitNoteLabel(s);
  }
  if (!s->marker.empty()) {
    const bool heading = DocxHeadingLevel(s) >= 0;
    if (!heading || !s->marker_bullet) // a heading never shows a bullet
      DocxEmitMarker(s, heading);
    s->marker.clear();
  }
}

static void DocxEmitText(DocxState *s, const std::string &raw, bool preserve) {
  size_t begin = 0, end = raw.size();
  if (!preserve) {
    while (begin < end && isspace((unsigned char)raw[begin]))
      begin++;
    while (end > begin && isspace((unsigned char)raw[end - 1]))
      end--;
  }
  bool visible = true;
  bool prepared = false;
  s->out.clear();
  for (size_t i = begin; i < end; i++) {
    unsigned char c = (unsigned char)raw[i];
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
      s->pending_space = true;
      continue;
    }
    if (!prepared) {
      prepared = true;
      visible = DocxPrepareRun(s);
      if (!visible)
        break;
    }
    if (s->pending_space) {
      if (!s->last_ws || !s->out.empty())
        s->out.push_back(' ');
      s->pending_space = false;
    }
    s->out.push_back((char)c);
  }
  if (!visible || s->out.empty())
    return;
  DocxBeginContent(s);
  if (s->flow)
    book_xml_parser_support::KeepRtlPreformatted(s->parsedata, s->out.data(),
                                                 s->out.size());
  DocxEmitRaw(s, s->out.c_str(), (int)s->out.size());
  s->heading_text += s->out;
  s->has_words = true;
}

// A reference mark in the body: "[n]", linked to the note.
static void DocxEmitNoteRef(DocxState *s, bool endnote, const char *id) {
  if (!id || !*id || strlen(id) > kDocxNoteIdMax || !s->in_p || s->notes_mode)
    return;
  const std::string key = std::string(endnote ? "e" : "f") + id;
  int number = 0;
  std::map<std::string, int>::const_iterator it = s->note_numbers.find(key);
  if (it != s->note_numbers.end()) {
    number = it->second;
  } else {
    if (s->note_numbers.size() >= kDocxNoteCountMax)
      return;
    number = endnote ? ++s->end_count : ++s->foot_count;
    s->note_numbers[key] = number;
  }
  if (!DocxPrepareRun(s))
    return;
  DocxBeginContent(s);
  s->has_words = true;
  s->pending_space = false;
  DocxEmitLink(s, NoteHref(endnote, id, false),
               NoteLabel(endnote, number), NoteHref(endnote, id, true), true);
}

// A picture: JPEG/PNG parts only; anything else (EMF, WMF, GIF...) is skipped.
static void DocxEmitImage(DocxState *s, const PictureRef &picture) {
  const std::string &rid = picture.rid;
  parsedata_t *p = s->parsedata;
  if (!p || !p->ts || !p->book || !s->in_p || !s->images_enabled || !s->images ||
      rid.empty())
    return;
  std::map<std::string, std::string>::const_iterator it = s->images->find(rid);
  if (it == s->images->end())
    return;
  const std::string &target = it->second;
  const size_t dot = target.find_last_of('.');
  if (dot == std::string::npos)
    return;
  std::string ext = target.substr(dot + 1);
  for (size_t i = 0; i < ext.size(); i++)
    ext[i] = (char)tolower((unsigned char)ext[i]);
  if (ext != "png" && ext != "jpg" && ext != "jpeg" && ext != "jpe")
    return;
  if (!DocxPrepareRun(s))
    return;
  DocxBeginContent(s);
  if (s->pending_space && !s->last_ws)
    DocxEmitRaw(s, " ", 1);
  s->pending_space = false;
  DocxFlush(s);
  // The width means what it does in EPUB: it can only shrink the picture.
  char width[16];
  snprintf(width, sizeof(width), "%d", picture.width);
  const char *attr[5] = {"src", target.c_str(),
                         picture.width > 0 ? "width" : NULL, width, NULL};
  ImageHandlerFns fns;
  fns.linefeed = DocxLinefeed;
  fns.advance_screen = book_xml_parser_support::AdvanceParsedScreen;
  fns.advance_page_overflow = book_xml_parser_support::AdvanceParsedPageOnOverflow;
  fns.emit_chardata = DocxEmitChardata;
  epub_css_class_map::CssClassMargins css;
  // Pictures are placed as they always were, not as a paragraph's leading one.
  const bool in_paragraph = p->in_paragraph;
  p->in_paragraph = false;
  HandleInlineImageStart(p, p->ts, attr, css, fns);
  parse_pop(p);
  p->in_paragraph = in_paragraph;
  // A block picture ended the line; after an inline one a space still counts.
  s->last_ws = !p->linebegan;
}

static void DocxBeginParagraph(DocxState *s) {
  DocxFlush(s); // queued text must be on its page before the page count is read
  s->in_p = true;
  s->in_ppr = false;
  s->style_id.clear();
  s->outline = -1;
  s->page_break_before = -1;
  s->section_end = false;
  s->numbered = false;
  s->num_id = s->ilvl = -1;
  s->mark_deleted = false;
  s->marker.clear();
  s->has_text = false;
  s->has_words = false;
  s->heading_text.clear();
  s->para_page = s->book ? s->book->GetPageCount() : 0;
  s->pending_space = false;
  s->para_props_ready = false;
  s->run_dirty = true;
  s->jc = s->bidi = -1;
}

static void DocxCloseFlow(DocxState *s) {
  if (!s->flow)
    return;
  s->flow = false;
  book_xml_parser_support::CloseFlowParagraph(s->parsedata, s->has_words);
}

static void DocxCloseParagraph(DocxState *s) {
  if (!s->in_p)
    return;
  s->in_p = false;
  s->in_ppr = false;
  if (!s->has_text)
    return; // empty paragraphs (spacers, bare page breaks) add no blank lines
  const int level = DocxHeadingLevel(s);
  if (level >= 0 && s->book && !s->notes_mode)
    AddChapterAtPageIfUnique(s->book, s->para_page, s->heading_text, (u8)level);
  if (s->flow) {
    DocxCloseFlow(s);
    s->pending_space = false;
    s->last_ws = true;
    return;
  }
  if (s->table_depth > 0) {
    // The row decides what follows: a new line or the next cell.
    s->cell_break_owed = s->has_words || s->parsedata->linebegan;
    s->pending_space = false;
    s->last_ws = true;
    return;
  }
  if (!s->has_words) {
    // A picture-only paragraph: a block picture already ended the line, a
    // small one is still on it.
    if (s->parsedata->linebegan)
      DocxEmitRaw(s, "\n", 1);
    s->pending_space = false;
    return;
  }
  DocxEmitRaw(s, "\n\n", 2);
  if (s->heading_aligned) {
    s->heading_aligned = false;
    DocxFlush(s);
    s->parsedata->block_text_align_stack[0] = false;
    book_xml_parser_support::RestoreActiveBlockTextAlignMarker(s->parsedata);
  }
  s->pending_space = false;
}

static void DocxAddBoxItem(DocxState *s, const std::string &text,
                           const PictureRef *picture) {
  if (s->box.size() >= kDocxBoxItemMax ||
      s->box_bytes + text.size() > kDocxBoxTextMax)
    return;
  BoxItem item;
  item.text = text;
  item.picture.width = 0;
  if (picture)
    item.picture = *picture;
  s->box_bytes += text.size();
  s->box.push_back(item);
}

static void DocxEndBoxParagraph(DocxState *s) {
  if (!s->box_text.empty())
    DocxAddBoxItem(s, s->box_text, NULL);
  s->box_text.clear();
}

static void DocxBoxText(DocxState *s, const std::string &text) {
  if (s->box_text.size() + text.size() <= kDocxBoxTextMax)
    s->box_text += text;
}

// A text box is read while its host paragraph is open, so its content follows
// that paragraph as paragraphs of its own.
static void DocxEndParagraph(DocxState *s) {
  if (!s->in_p)
    return;
  const bool section_end = s->section_end;
  DocxCloseParagraph(s);
  std::vector<BoxItem> box;
  box.swap(s->box);
  s->box_bytes = 0;
  for (size_t i = 0; i < box.size(); i++) {
    DocxBeginParagraph(s);
    s->rstyle.clear();
    s->run_direct = RunProps();
    if (box[i].picture.rid.empty())
      DocxEmitText(s, box[i].text, true);
    else
      DocxEmitImage(s, box[i].picture);
    DocxCloseParagraph(s);
  }
  if (section_end)
    s->section_pending = true;
}

// An element inside w:drawing / w:pict: picture references and text boxes.
static void DocxStartInDrawing(DocxState *s, const char *local,
                               const char **attr) {
  if (!strcmp(local, "drawing") || !strcmp(local, "pict")) {
    s->drawing_depth++;
    s->extent_width = 0;
  } else if (!strcmp(local, "extent")) {
    const char *cx = XmlAttr(attr, "cx");
    const long long emu = cx ? atoll(cx) : 0;
    s->extent_width = emu <= 0 ? 0
        : emu >= kDocxPictureWidthMax * kDocxEmuPerPx
            ? kDocxPictureWidthMax
            : (int)((emu + kDocxEmuPerPx / 2) / kDocxEmuPerPx);
  } else if (!strcmp(local, "shape") || !strcmp(local, "rect")) {
    // VML: a CSS-like style, "width:60pt;height:45pt".
    const char *style = XmlAttr(attr, "style");
    s->extent_width = style ? book_xml_css_resolver::ParseImgWidthPx(
                                  NULL, style, kDocxPictureWidthMax, 16)
                            : 0;
  } else if (!strcmp(local, "txbxContent")) {
    s->txbx_depth++;
  } else if (!strcmp(local, "blip") || !strcmp(local, "imagedata")) {
    const char *rid = XmlAttr(attr, local[0] == 'b' ? "embed" : "id");
    if (!rid || !*rid || strlen(rid) > kDocxStyleStringMax)
      return;
    PictureRef picture;
    picture.rid = rid;
    picture.width = s->extent_width;
    if (s->txbx_depth > 0) {
      DocxEndBoxParagraph(s);
      DocxAddBoxItem(s, std::string(), &picture);
    } else if (s->drawing_embeds.size() < kDocxBoxItemMax) {
      s->drawing_embeds.push_back(picture);
    }
  } else if (s->txbx_depth <= 0) {
    return;
  } else if (!strcmp(local, "p")) {
    DocxEndBoxParagraph(s); // a box inside a box interrupts its paragraph
  } else if (!strcmp(local, "t")) {
    const char *space = XmlAttr(attr, "space");
    s->in_t = true;
    s->t_preserve = space && !strcmp(space, "preserve");
    s->t_buf.clear();
  } else if (!strcmp(local, "br") || !strcmp(local, "cr") ||
             !strcmp(local, "tab")) {
    DocxBoxText(s, " ");
  } else if (!strcmp(local, "noBreakHyphen")) {
    DocxBoxText(s, "-");
  }
}

static void DocxEndInDrawing(DocxState *s, const char *local) {
  if (!strcmp(local, "t") && s->in_t) {
    s->in_t = false;
    DocxBoxText(s, s->t_preserve ? s->t_buf : Trim(s->t_buf));
    s->t_buf.clear();
  } else if (!strcmp(local, "p")) {
    DocxEndBoxParagraph(s);
  } else if (!strcmp(local, "txbxContent")) {
    if (s->txbx_depth > 0)
      s->txbx_depth--;
  } else if ((!strcmp(local, "drawing") || !strcmp(local, "pict")) &&
             --s->drawing_depth == 0) {
    for (size_t i = 0; i < s->drawing_embeds.size(); i++) {
      // The extent of a group is the whole group, not each picture in it.
      if (s->drawing_embeds.size() > 1)
        s->drawing_embeds[i].width = 0;
      DocxEmitImage(s, s->drawing_embeds[i]);
    }
    s->drawing_embeds.clear();
  }
}

// Start of a w:footnote / w:endnote in word/footnotes.xml or endnotes.xml.
static void DocxBeginNote(DocxState *s, const char **attr) {
  const char *type = XmlAttr(attr, "type");
  const char *id = XmlAttr(attr, "id");
  // Separators and continuation notices have a w:type other than "normal".
  if ((type && strcmp(type, "normal")) || !id || !*id ||
      strlen(id) > kDocxNoteIdMax) {
    s->skip_depth = 1;
    return;
  }
  const std::string key = std::string(s->notes_endnotes ? "e" : "f") + id;
  std::map<std::string, int>::const_iterator it = s->note_numbers.find(key);
  if (it == s->note_numbers.end()) {
    s->skip_depth = 1; // never cited in the body
    return;
  }
  if (!s->notes_heading_done) {
    s->notes_heading_done = true;
    DocxPageBreak(s);
    const u16 page = s->book ? s->book->GetPageCount() : 0;
    DocxApplyStyle(s, true, false, false, false, false, false);
    DocxEmitRaw(s, "Notes\n\n", 7);
    if (s->book)
      AddChapterAtPageIfUnique(s->book, page, "Notes", 0);
  }
  s->note_active = true;
  s->in_body = true;
  s->label_pending = true;
  s->note_id = id;
  s->note_number = it->second;
}

static void docx_start(void *userdata, const char *el, const char **attr) {
  DocxState *s = (DocxState *)userdata;
  if (s->skip_depth > 0) {
    s->skip_depth++;
    return;
  }
  const char *local = XmlLocalName(el);
  if (s->in_ppr && !strcmp(local, "del"))
    s->mark_deleted = true;
  if (DocxIsSkippedSubtree(local)) {
    s->skip_depth = 1;
    return;
  }
  if (s->drawing_depth > 0) {
    DocxStartInDrawing(s, local, attr);
    return;
  }
  if (s->notes_mode) {
    if (!strcmp(local, "footnote") || !strcmp(local, "endnote")) {
      DocxBeginNote(s, attr);
      return;
    }
  } else if (!strcmp(local, "body")) {
    s->in_body = true;
    return;
  }
  if (!s->in_body)
    return;

  if (!strcmp(local, "p")) {
    DocxBeginParagraph(s);
  } else if (!strcmp(local, "pPr")) {
    if (s->in_p)
      s->in_ppr = true;
  } else if (s->in_ppr) {
    const char *val = XmlAttr(attr, "val");
    if (!strcmp(local, "pStyle") && val) {
      if (strlen(val) <= kDocxStyleStringMax) {
        s->style_id = val;
        s->para_props_ready = false;
        s->run_dirty = true;
      }
    } else if (!strcmp(local, "outlineLvl") && val) {
      s->outline = atoi(val);
    } else if (!strcmp(local, "pageBreakBefore")) {
      s->page_break_before = OnOffValue(val);
    } else if (!strcmp(local, "jc")) {
      s->jc = JcValue(val);
    } else if (!strcmp(local, "bidi") && !s->section_end) { // sectPr has one too
      s->bidi = OnOffValue(val);
    } else if (!strcmp(local, "sectPr")) {
      s->section_end = true;
    } else if (!strcmp(local, "numPr")) {
      s->numbered = true;
    } else if (!strcmp(local, "numId") && val) {
      s->num_id = docx_numbering::ParseId(val);
      if (s->num_id == 0)
        s->numbered = false; // numId 0 removes the paragraph from its list
    } else if (!strcmp(local, "ilvl")) {
      s->ilvl = docx_numbering::ParseId(val);
    }
  } else if (!strcmp(local, "r")) {
    s->in_r = true;
    s->in_rpr = false;
    s->rstyle.clear();
    s->run_direct = RunProps();
    s->run_dirty = true;
  } else if (s->in_rpr) {
    const char *val = XmlAttr(attr, "val");
    if (!strcmp(local, "rStyle") && val) {
      if (strlen(val) <= kDocxStyleStringMax)
        s->rstyle = val;
    } else {
      ApplyRprElement(local, attr, &s->run_direct);
    }
  } else if (!strcmp(local, "rPr")) {
    if (s->in_r)
      s->in_rpr = true;
  } else if (!strcmp(local, "drawing") || !strcmp(local, "pict")) {
    if (s->in_p) {
      s->drawing_depth = 1;
      s->txbx_depth = 0;
      s->extent_width = 0;
      s->box_text.clear();
    } else {
      s->skip_depth = 1;
    }
  } else if (s->in_p && !strcmp(local, "footnoteReference")) {
    DocxEmitNoteRef(s, false, XmlAttr(attr, "id"));
  } else if (s->in_p && !strcmp(local, "endnoteReference")) {
    DocxEmitNoteRef(s, true, XmlAttr(attr, "id"));
  } else if (!strcmp(local, "tbl")) {
    s->table_depth++;
    if (s->table_depth <= kDocxTableDepthMax)
      s->rows.push_back(TableRow());
  } else if (!strcmp(local, "tr")) {
    if (TableRow *row = DocxRow(s))
      *row = TableRow();
  } else if (!strcmp(local, "tc")) {
    TableRow *row = DocxRow(s);
    if (row && row->cells < kDocxTableCellMax)
      row->cells++;
  } else if (!strcmp(local, "t")) {
    const char *space = XmlAttr(attr, "space");
    s->in_t = true;
    s->t_preserve = space && !strcmp(space, "preserve");
    s->t_buf.clear();
  } else if (s->in_p && !strcmp(local, "tab")) {
    if (DocxPrepareRun(s)) {
      DocxBeginContent(s);
      DocxEmitTab(s);
      DocxHeadingSpace(s);
      s->pending_space = false;
    }
  } else if (s->in_p && !strcmp(local, "br")) {
    const char *type = XmlAttr(attr, "type");
    if (type && !strcmp(type, "page")) {
      DocxPageBreak(s);
    } else if (DocxPrepareRun(s)) {
      DocxBeginContent(s);
      DocxBreakLine(s);
      DocxHeadingSpace(s);
      s->pending_space = false;
    }
  } else if (s->in_p && !strcmp(local, "cr")) {
    if (DocxPrepareRun(s)) {
      DocxBeginContent(s);
      DocxBreakLine(s);
      DocxHeadingSpace(s);
      s->pending_space = false;
    }
  } else if (s->in_p && !strcmp(local, "noBreakHyphen")) {
    if (DocxPrepareRun(s)) {
      DocxBeginContent(s);
      if (s->pending_space && !s->last_ws) {
        DocxEmitRaw(s, " ", 1);
        DocxHeadingSpace(s);
      }
      s->pending_space = false;
      DocxEmitRaw(s, "-", 1);
      s->heading_text.push_back('-');
      s->has_words = true;
    }
  }
}

static void docx_chardata(void *userdata, const char *txt, int txtlen) {
  DocxState *s = (DocxState *)userdata;
  if (s->skip_depth > 0 || !s->in_t || !txt || txtlen <= 0)
    return;
  if (s->t_buf.size() + (size_t)txtlen > kDocxTextRunMax)
    return;
  s->t_buf.append(txt, (size_t)txtlen);
}

static void docx_end(void *userdata, const char *el) {
  DocxState *s = (DocxState *)userdata;
  if (s->skip_depth > 0) {
    s->skip_depth--;
    return;
  }
  const char *local = XmlLocalName(el);
  if (s->drawing_depth > 0) {
    DocxEndInDrawing(s, local);
    return;
  }
  if (!strcmp(local, "t") && s->in_t) {
    s->in_t = false;
    if (s->in_p)
      DocxEmitText(s, s->t_buf, s->t_preserve);
    s->t_buf.clear();
  } else if (!strcmp(local, "pPr")) {
    // Both kinds of pageBreakBefore are known now; Word ignores it in tables.
    if (s->in_ppr && s->table_depth == 0 &&
        (s->page_break_before >= 0
             ? s->page_break_before == 1
             : StylePageBreakBefore(*s->styles, s->style_id)))
      DocxPageBreak(s);
    // Counted here so that empty paragraphs count too.
    if (s->in_ppr)
      DocxResolveMarker(s);
    s->in_ppr = false;
  } else if (!strcmp(local, "rPr")) {
    s->in_rpr = false;
  } else if (!strcmp(local, "r")) {
    s->in_r = false;
    s->in_rpr = false;
  } else if (!strcmp(local, "p")) {
    DocxEndParagraph(s);
  } else if (!strcmp(local, "tr")) {
    DocxEndRow(s);
  } else if (!strcmp(local, "tbl")) {
    if (DocxRow(s))
      s->rows.pop_back();
    if (s->table_depth > 0)
      s->table_depth--;
    if (s->table_depth == 0) {
      // The last row's line, then a blank one.
      if (s->cell_break_owed)
        DocxEmitRaw(s, "\n", 1);
      s->cell_break_owed = false;
      DocxEmitRaw(s, "\n", 1);
    }
  } else if (s->notes_mode && (!strcmp(local, "footnote") ||
                               !strcmp(local, "endnote"))) {
    s->note_active = false;
    s->in_body = false;
    s->label_pending = false;
  } else if (!strcmp(local, "body")) {
    s->in_body = false;
  }
}

// ---------------------------------------------------------------------------
// Relationship parts: where the main part, styles, notes and pictures are.

// "a/b/c.xml" -> "a/b/"
static std::string PartDir(const std::string &part) {
  const size_t slash = part.find_last_of('/');
  return slash == std::string::npos ? std::string() : part.substr(0, slash + 1);
}

// "a/b/c.xml" -> "a/b/_rels/c.xml.rels"
static std::string RelsPathFor(const std::string &part) {
  const std::string dir = PartDir(part);
  return dir + "_rels/" + part.substr(dir.size()) + ".rels";
}

// Zip entry name of a relationship target, absolute or relative to `dir`.
static std::string ResolvePartName(const std::string &dir, const char *target) {
  const std::string in = (*target == '/') ? std::string(target) : dir + target;
  std::string out;
  size_t begin = 0;
  while (begin <= in.size()) {
    size_t end = in.find('/', begin);
    if (end == std::string::npos)
      end = in.size();
    const std::string segment = in.substr(begin, end - begin);
    if (segment == "..") {
      const size_t slash = out.find_last_of('/');
      out.erase(slash == std::string::npos ? 0 : slash);
    } else if (!segment.empty() && segment != ".") {
      if (!out.empty())
        out.push_back('/');
      out += segment;
    }
    begin = end + 1;
  }
  return out;
}

// What one .rels part names, as zip entry names.
struct RelsState {
  std::string dir; // of the part the relationships belong to
  bool want_images;
  std::map<std::string, std::string> images; // rId -> "/" + entry
  std::string document, styles, numbering, footnotes, endnotes;
  RelsState() : want_images(false) {}
  void Reset(const std::string &part) {
    dir = PartDir(part);
    images.clear();
    document.clear();
    styles.clear();
    numbering.clear();
    footnotes.clear();
    endnotes.clear();
  }
};

static bool EndsWith(const char *s, const char *suffix) {
  const size_t len = strlen(s), n = strlen(suffix);
  return len >= n && !strcmp(s + len - n, suffix);
}

static void rels_start(void *userdata, const char *el, const char **attr) {
  RelsState *r = (RelsState *)userdata;
  if (strcmp(XmlLocalName(el), "Relationship") != 0)
    return;
  const char *id = XmlAttr(attr, "Id");
  const char *type = XmlAttr(attr, "Type");
  const char *target = XmlAttr(attr, "Target");
  const char *mode = XmlAttr(attr, "TargetMode");
  if (!id || !type || !target || (mode && !strcmp(mode, "External")) ||
      strlen(id) > kDocxStyleStringMax || strlen(target) > kDocxRelTargetMax)
    return;
  const std::string name = ResolvePartName(r->dir, target);
  if (EndsWith(type, "/image")) {
    if (r->want_images && r->images.size() < kDocxRelCountMax)
      r->images[id] = "/" + name;
  } else if (EndsWith(type, "/officeDocument")) {
    r->document = name;
  } else if (EndsWith(type, "/styles")) {
    r->styles = name;
  } else if (EndsWith(type, "/numbering")) {
    r->numbering = name;
  } else if (EndsWith(type, "/footnotes")) {
    r->footnotes = name;
  } else if (EndsWith(type, "/endnotes")) {
    r->endnotes = name;
  }
}

// Locate `entry_name` and refuse it when its declared size exceeds `max_bytes`
// (minizip never returns more than the declared size, so this bounds work).
static bool OpenBoundedEntry(unzFile uf, const char *entry_name,
                             unsigned long max_bytes) {
  if (unzLocateFile(uf, entry_name, 2) != UNZ_OK)
    return false;
  unz_file_info info;
  if (unzGetCurrentFileInfo(uf, &info, NULL, 0, NULL, 0, NULL, 0) != UNZ_OK)
    return false;
  if (info.uncompressed_size > max_bytes)
    return false;
  return unzOpenCurrentFile(uf) == UNZ_OK;
}

} // namespace

namespace docx_loader {

struct Preparation::State {
  enum Phase { PackageRels, Rels, Styles, Numbering, Body, Notes, Finish, Done };
  Book *book;
  unzFile uf;
  XML_Parser parser;
  Phase phase;
  int note_part;
  bool note_rels_done;
  bool entry_open;
  bool images_enabled;
  u8 error;
  ReflowPreparation::Result result;
  size_t entry_size, entry_read;
  std::vector<char> buffer;
  std::string main_part, styles_part, numbering_part, note_parts[2];
  StyleMap styles;
  StyleInfo doc_defaults;
  std::string default_style;
  RelsState rels;
  StylesState styles_state;
  docx_numbering::Numbering numbering;
  std::unique_ptr<parsedata_t> parsedata;
  DocxState docx;
  xml_parse_utils::XmlParseResult parse_error;

  State()
      : book(NULL), uf(NULL), parser(NULL), phase(PackageRels), note_part(0),
        note_rels_done(false),
        entry_open(false), images_enabled(false), error(0),
        result(ReflowPreparation::Pending), entry_size(0), entry_read(0) {
    main_part = "word/document.xml";
    styles_state.styles = &styles;
    styles_state.depth = 0;
    styles_state.style_depth = 0;
    styles_state.in_style_ppr = false;
    styles_state.in_style_rpr = false;
    styles_state.in_defaults = false;
    styles_state.defaults = &doc_defaults;
    styles_state.default_style = &default_style;
  }
  // The language of the document picks the hyphenation patterns: the one in
  // w:docDefaults, else the default paragraph style's.
  void SetLanguageFromStyles() {
    std::string lang = doc_defaults.lang;
    std::string cur = default_style;
    for (int hop = 0; hop < 8 && lang.empty() && !cur.empty(); hop++) {
      StyleMap::const_iterator it = styles.find(cur);
      if (it == styles.end())
        break;
      lang = it->second.lang;
      cur = it->second.based_on;
    }
    if (!lang.empty())
      book->SetLanguage(lang);
  }
  ~State() {
    EndPart();
    if (uf)
      unzClose(uf);
  }
  // Opens `entry` and a parser over it. False when the part is absent or
  // oversized, or the parser cannot be created (then `*no_memory` is set).
  bool BeginPart(const char *entry, unsigned long max_bytes,
                 XML_StartElementHandler start, XML_EndElementHandler end,
                 XML_CharacterDataHandler chars, void *user, bool *no_memory) {
    if (!OpenBoundedEntry(uf, entry, max_bytes))
      return false;
    unz_file_info info;
    entry_size =
        unzGetCurrentFileInfo(uf, &info, NULL, 0, NULL, 0, NULL, 0) == UNZ_OK
            ? (size_t)info.uncompressed_size
            : 0;
    entry_read = 0;
    parser = XML_ParserCreate(NULL);
    if (!parser) {
      unzCloseCurrentFile(uf);
      *no_memory = true;
      return false;
    }
    xml_parse_utils::SeedHashSalt(parser);
    XML_SetUserData(parser, user);
    XML_SetElementHandler(parser, start, end);
    if (chars)
      XML_SetCharacterDataHandler(parser, chars);
    entry_open = true;
    return true;
  }
  void EndPart() {
    if (parser) {
      XML_ParserFree(parser);
      parser = NULL;
    }
    if (entry_open && uf)
      unzCloseCurrentFile(uf);
    entry_open = false;
  }
  // The part a relationship named, or Word's usual name when it is not there.
  std::string PartOr(const std::string &named, const char *usual) const {
    if (!named.empty() && unzLocateFile(uf, named.c_str(), 2) == UNZ_OK)
      return named;
    return usual;
  }
  // Runs one step of a relationships part; true when done with it. A missing
  // or broken one only costs what it names.
  bool StepRels(const std::string &entry, bool *no_memory) {
    if (!entry_open)
      return !BeginPart(entry.c_str(), kDocxRelsMaxBytes, rels_start, NULL,
                        NULL, &rels, no_memory);
    const int r = Feed();
    if (r < 0)
      rels.images.clear();
    if (r > 0)
      return false;
    EndPart();
    return true;
  }
  // One chunk of the open part: 1 more to come, 0 finished, -1 error.
  int Feed() {
    const int len =
        unzReadCurrentFile(uf, buffer.data(), (unsigned)buffer.size());
    if (len < 0)
      return -1;
    const bool final = (len == 0);
    if (XML_Parse(parser, buffer.data(), len, final) == XML_STATUS_ERROR) {
      parse_error = xml_parse_utils::XmlParseResult();
      parse_error.ok = false;
      parse_error.error_code = XML_GetErrorCode(parser);
      parse_error.error_line = (int)XML_GetCurrentLineNumber(parser);
      parse_error.error_column = (int)XML_GetCurrentColumnNumber(parser);
      return -1;
    }
    entry_read += (size_t)len;
    return final ? 0 : 1;
  }
  ReflowPreparation::Result Fail(u8 code) {
    error = code;
    EndPart();
    return result = code == XML_ERROR_NO_MEMORY ? ReflowPreparation::NoMemory
                                                 : ReflowPreparation::Failed;
  }
};

Preparation::Preparation() : state_(NULL) {}
Preparation::~Preparation() { delete state_; }

bool Preparation::Begin(Book *book, const std::string &path) {
  delete state_;
  state_ = new (std::nothrow) State;
  if (!state_)
    return false;
  State &s = *state_;
  if (!book || path.empty()) {
    s.error = BOOK_ERR_CORRUPT;
    s.result = ReflowPreparation::Failed;
    return false;
  }
  s.book = book;
  s.uf = zip_buffered_open::Open(path.c_str());
  if (!s.uf) {
    s.error = BOOK_ERR_CORRUPT;
    s.result = ReflowPreparation::Failed;
    return false;
  }
  s.buffer.resize(kDocxChunkBytes);
  s.images_enabled = book->GetEbookImagesEnabled();
  s.rels.want_images = s.images_enabled;
  book->ClearInlineLinks();
  book->ClearChapterAnchors();
  book->ClearInlineImages();

  const BookParseDeps deps = BuildBookParseDeps(book);
  s.parsedata.reset(new (std::nothrow) parsedata_t);
  if (!s.parsedata) {
    s.error = XML_ERROR_NO_MEMORY;
    s.result = ReflowPreparation::NoMemory;
    return false;
  }
  parsedata_t &pd = *s.parsedata;
  parse_init(&pd);
  pd.reporter = deps.reporter;
  pd.ts = deps.ts;
  if (deps.ts) {
    // A style token can precede the first glyph, so the page is never empty
    // when text arrives: start the pen where Page::Draw starts it.
    pd.pen.x = deps.ts->margin.left;
    pd.pen.y = deps.ts->margin.top + deps.ts->GetHeight();
  }
  pd.prefs = deps.prefs;
  pd.book = book;
  pd.docpath = kDocxDocPath;
  // Adjacent runs of one paragraph wrap as one text, like EPUB inline text.
  pd.coalesce_text_segments = true;
  // Preformatted (tables, headings) except inside the flow paragraphs. Not
  // TAG_PRE, which would rule out hyphenation in those.
  parse_push(&pd, TAG_UNKNOWN);
  pd.style_white_space_stack[0] =
      (u8)book_xml_css_style_utils::WhiteSpaceMode::PreWrap + 1;
  book->ClearChapters();
  book->ClearTocConfidence();

  s.docx.parsedata = &pd;
  s.docx.book = book;
  s.docx.styles = &s.styles;
  s.docx.defaults = &s.doc_defaults;
  s.docx.default_style = &s.default_style;
  s.docx.numbering = &s.numbering;
  s.docx.images = &s.rels.images;
  s.docx.images_enabled = s.images_enabled;
  return true;
}

void Preparation::Cancel() {
  if (!state_)
    return;
  state_->EndPart();
  if (state_->result == ReflowPreparation::Pending)
    state_->result = ReflowPreparation::Cancelled;
}

ReflowPreparation::Result Preparation::GetResult() const {
  return state_ ? state_->result : ReflowPreparation::NoMemory;
}

u8 Preparation::ErrorCode() const {
  if (!state_)
    return XML_ERROR_NO_MEMORY;
  return state_->error ? state_->error : BOOK_ERR_CORRUPT;
}

ReflowPreparation::Result Preparation::Step() {
  if (!state_)
    return ReflowPreparation::NoMemory;
  State &s = *state_;
  if (s.result != ReflowPreparation::Pending)
    return s.result;
  bool no_memory = false;
  switch (s.phase) {
  case State::PackageRels:
    if (s.StepRels("_rels/.rels", &no_memory)) {
      if (no_memory)
        return s.Fail(XML_ERROR_NO_MEMORY);
      s.main_part = s.PartOr(s.rels.document, "word/document.xml");
      s.rels.Reset(s.main_part);
      s.phase = State::Rels;
    }
    break;
  case State::Rels:
    if (s.StepRels(RelsPathFor(s.main_part), &no_memory)) {
      if (no_memory)
        return s.Fail(XML_ERROR_NO_MEMORY);
      s.styles_part = s.PartOr(s.rels.styles, "word/styles.xml");
      s.numbering_part = s.PartOr(s.rels.numbering, "word/numbering.xml");
      s.note_parts[0] = s.PartOr(s.rels.footnotes, "word/footnotes.xml");
      s.note_parts[1] = s.PartOr(s.rels.endnotes, "word/endnotes.xml");
      s.phase = State::Styles;
    }
    break;
  case State::Styles:
    if (!s.entry_open) {
      if (!s.BeginPart(s.styles_part.c_str(), kDocxStylesMaxBytes, styles_start,
                       styles_end, NULL, &s.styles_state, &no_memory)) {
        if (no_memory)
          return s.Fail(XML_ERROR_NO_MEMORY);
        s.phase = State::Numbering; // absent styles only cost heading detection
      }
    } else {
      const int r = s.Feed();
      if (r < 0) {
        s.styles.clear();
        s.doc_defaults = StyleInfo();
        s.default_style.clear();
      }
      if (r <= 0) {
        s.EndPart();
        s.SetLanguageFromStyles();
        s.phase = State::Numbering;
      }
    }
    break;
  case State::Numbering:
    if (!s.entry_open) {
      if (!s.BeginPart(s.numbering_part.c_str(), kDocxNumberingMaxBytes,
                       docx_numbering::Numbering::StartElement,
                       docx_numbering::Numbering::EndElement, NULL,
                       &s.numbering, &no_memory)) {
        if (no_memory)
          return s.Fail(XML_ERROR_NO_MEMORY);
        s.phase = State::Body; // absent numbering only costs list numbers
      }
    } else {
      const int r = s.Feed();
      if (r < 0)
        s.numbering.Clear();
      if (r <= 0) {
        s.EndPart();
        s.phase = State::Body;
      }
    }
    break;
  case State::Body:
    if (!s.entry_open) {
      if (!s.BeginPart(s.main_part.c_str(), kDocxDocumentMaxBytes, docx_start,
                       docx_end, docx_chardata, &s.docx, &no_memory)) {
        parse_pop(s.parsedata.get());
        return s.Fail(no_memory ? XML_ERROR_NO_MEMORY : BOOK_ERR_CORRUPT);
      }
    } else {
      const int r = s.Feed();
      if (r < 0) {
        if (s.parsedata->reporter)
          s.parsedata->reporter->PrintStatus(
              xml_parse_utils::FormatXmlParseError(s.parse_error).c_str());
        parse_pop(s.parsedata.get());
        s.book->ClearChapters();
        s.book->ClearTocConfidence();
        return s.Fail(BOOK_ERR_CORRUPT);
      }
      if (r == 0) {
        s.EndPart();
        s.phase = State::Notes;
      }
    }
    break;
  case State::Notes: {
    // Footnotes, then endnotes, after the body, each with the pictures its own
    // relationships name. A broken notes part only loses its notes.
    if (s.note_part >= 2 || s.docx.note_numbers.empty()) {
      s.phase = State::Finish;
    } else if (!s.note_rels_done) {
      const std::string &part = s.note_parts[s.note_part];
      if (!s.entry_open)
        s.rels.Reset(part);
      if (!s.images_enabled || s.StepRels(RelsPathFor(part), &no_memory)) {
        if (no_memory)
          return s.Fail(XML_ERROR_NO_MEMORY);
        s.note_rels_done = true;
      }
    } else if (!s.entry_open) {
      if (!s.BeginPart(s.note_parts[s.note_part].c_str(), kDocxNotesMaxBytes,
                       docx_start, docx_end, docx_chardata, &s.docx,
                       &no_memory)) {
        if (no_memory)
          return s.Fail(XML_ERROR_NO_MEMORY);
        s.note_part++;
        s.note_rels_done = false;
      } else {
        s.docx.ResetPartState();
        s.docx.notes_mode = true;
        s.docx.notes_endnotes = (s.note_part == 1);
      }
    } else if (s.Feed() <= 0) {
      DocxCloseFlow(&s.docx); // a broken part can stop inside a paragraph
      s.EndPart();
      s.note_part++;
      s.note_rels_done = false;
    }
    break;
  }
  case State::Finish:
    unzClose(s.uf);
    s.uf = NULL;
    // Flush first: what is queued is laid out preformatted, as it was meant.
    DocxFlush(&s.docx);
    parse_pop(s.parsedata.get());
    FinalizePlainPage(s.parsedata.get());
    SetNonEpubTocConfidence(s.book, true);
    s.phase = State::Done;
    s.result = ReflowPreparation::Complete;
    break;
  case State::Done:
    break;
  }
  return s.result;
}

const char *Preparation::Label() const {
  return "reading document... B: cancel";
}

unsigned Preparation::Progress() const {
  return state_ && state_->phase == State::Body ? (unsigned)state_->entry_read
                                                : 0;
}

unsigned Preparation::Total() const {
  return state_ && state_->phase == State::Body ? (unsigned)state_->entry_size
                                                : 0;
}

u8 ParseDocxFile(Book *book, const char *path) {
  if (!book || !path)
    return BOOK_ERR_CORRUPT;
  Preparation prep;
  if (!prep.Begin(book, path))
    return prep.ErrorCode();
  for (;;) {
    if (open_cancel_poll::Poll(book, book->GetStatusReporter(), "docx")) {
      prep.Cancel();
      return BOOK_ERR_CANCELLED;
    }
    const ReflowPreparation::Result r = prep.Step();
    if (r == ReflowPreparation::Pending)
      continue;
    return r == ReflowPreparation::Complete ? 0 : prep.ErrorCode();
  }
}

} // namespace docx_loader
