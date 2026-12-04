/*
    3dslibris - docx_loader.cpp

    DOCX (WordprocessingML) reflowable text loader, modelled on odt_loader.

    - word/styles.xml is parsed first (small, bounded) to resolve paragraph
      style ids to canonical names / outline levels, so localized style ids
      ("Titre1") still become chapters.
    - word/document.xml is streamed through expat straight from the zip entry
      in fixed-size chunks; it is never held in memory as a whole.
    - Text is emitted as plain flowing text (like ODT); run formatting,
      images and drawings are intentionally not rendered.
*/

#include "formats/docx/docx_loader.h"

#include <ctype.h>
#include <map>
#include <memory>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#include "book/book_parse_deps.h"
#include "book/book_xml.h"
#include "book/book_xml_parser_support.h"
#include "book/page.h"
#include "formats/common/book_error.h"
#include "formats/common/xml_parse_utils.h"
#include "minizip/unzip.h"
#include "parse.h"
#include "shared/string_utils.h"

namespace {

static const unsigned long kDocxDocumentMaxBytes = 24ul * 1024ul * 1024ul;
static const unsigned long kDocxStylesMaxBytes = 2ul * 1024ul * 1024ul;
static const size_t kDocxStyleCountMax = 4096;
static const size_t kDocxStyleStringMax = 128;
static const size_t kDocxTextRunMax = 1024 * 1024;
static const size_t kDocxChunkBytes = 16 * 1024;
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

static bool ParsedataEndsWhitespace(parsedata_t *p) {
  if (!p || p->buflen <= 0)
    return true;
  u32 c = p->buf[p->buflen - 1];
  return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

// ---------------------------------------------------------------------------
// word/styles.xml

struct StyleInfo {
  std::string name;
  std::string based_on;
  int outline; // -1 when absent
  StyleInfo() : outline(-1) {}
};

typedef std::map<std::string, StyleInfo> StyleMap;

struct StylesState {
  StyleMap *styles;
  int depth;
  int style_depth;
  bool in_style_ppr;
  std::string current_id;
  StyleInfo current;
};

static void styles_start(void *userdata, const char *el, const char **attr) {
  StylesState *s = (StylesState *)userdata;
  s->depth++;
  const char *local = XmlLocalName(el);
  if (!strcmp(local, "style")) {
    const char *type = XmlAttr(attr, "type");
    const char *id = XmlAttr(attr, "styleId");
    s->style_depth = 0;
    s->current_id.clear();
    s->current = StyleInfo();
    if (id && (!type || !strcmp(type, "paragraph")) &&
        strlen(id) <= kDocxStyleStringMax) {
      s->current_id = id;
      s->style_depth = s->depth;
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
  } else if (!strcmp(local, "outlineLvl") && s->in_style_ppr && val) {
    int level = atoi(val);
    s->current.outline = (level >= 0 && level <= 8) ? level : -1;
  }
}

static void styles_end(void *userdata, const char *el) {
  StylesState *s = (StylesState *)userdata;
  const char *local = XmlLocalName(el);
  if (!strcmp(local, "pPr"))
    s->in_style_ppr = false;
  if (s->style_depth && s->depth == s->style_depth && !strcmp(local, "style")) {
    if (!s->current_id.empty() && s->styles->size() < kDocxStyleCountMax)
      (*s->styles)[s->current_id] = s->current;
    s->style_depth = 0;
    s->in_style_ppr = false;
  }
  s->depth--;
}

// Heading level (0-based) for a paragraph style id, or -1. Follows basedOn
// chains so custom styles derived from a heading stay headings.
static int StyleHeadingLevel(const StyleMap &styles, const std::string &id) {
  std::string cur = id;
  for (int hop = 0; hop < 8 && !cur.empty(); hop++) {
    StyleMap::const_iterator it = styles.find(cur);
    if (it == styles.end()) {
      int n = HeadingNumberFromName(cur.c_str());
      return n > 0 ? ClampLevel(n - 1) : -1;
    }
    int n = HeadingNumberFromName(it->second.name.c_str());
    if (n == 0)
      n = HeadingNumberFromName(cur.c_str());
    if (n > 0)
      return ClampLevel(n - 1);
    if (it->second.outline >= 0)
      return ClampLevel(it->second.outline);
    cur = it->second.based_on;
  }
  return -1;
}

// ---------------------------------------------------------------------------
// word/document.xml

struct DocxState {
  parsedata_t *parsedata;
  Book *book;
  const StyleMap *styles;
  int skip_depth;
  bool in_body;
  int table_depth;
  // paragraph
  bool in_p;
  bool in_ppr;
  std::string style_id;
  int outline;
  bool numbered;
  bool bullet_done;
  bool has_text;
  u16 para_page;
  std::string heading_text;
  // w:t
  bool in_t;
  bool t_preserve;
  std::string t_buf;
  bool pending_space;
  std::string out;
};

static bool DocxIsSkippedSubtree(const char *local) {
  return !strcmp(local, "del") || !strcmp(local, "delText") ||
         !strcmp(local, "moveFrom") || !strcmp(local, "instrText") ||
         !strcmp(local, "drawing") || !strcmp(local, "pict") ||
         !strcmp(local, "object") || !strcmp(local, "oMath") ||
         !strcmp(local, "oMathPara") || !strcmp(local, "pPrChange") ||
         !strcmp(local, "rPrChange") || !strcmp(local, "sectPrChange") ||
         !strcmp(local, "tblPrChange") || !strcmp(local, "Fallback") ||
         !strcmp(local, "footnoteReference") ||
         !strcmp(local, "endnoteReference");
}

static void DocxEmitRaw(DocxState *s, const char *txt, int len) {
  if (!s || !s->parsedata || !txt || len <= 0)
    return;
  xml::book::chardata(s->parsedata, txt, len);
}

// Content is about to be emitted: write the list bullet once per paragraph.
static void DocxBeginContent(DocxState *s) {
  if (s->has_text)
    return;
  s->has_text = true;
  if (s->numbered && !s->bullet_done) {
    s->bullet_done = true;
    DocxEmitRaw(s, "- ", 2);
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
  s->out.clear();
  for (size_t i = begin; i < end; i++) {
    unsigned char c = (unsigned char)raw[i];
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
      s->pending_space = true;
      continue;
    }
    if (s->pending_space) {
      if (!ParsedataEndsWhitespace(s->parsedata) || !s->out.empty())
        s->out.push_back(' ');
      s->pending_space = false;
    }
    s->out.push_back((char)c);
  }
  if (s->out.empty())
    return;
  DocxBeginContent(s);
  DocxEmitRaw(s, s->out.c_str(), (int)s->out.size());
  s->heading_text += s->out;
}

static void DocxPageBreak(DocxState *s) {
  parsedata_t *p = s->parsedata;
  if (!p || !p->ts)
    return;
  s->pending_space = false;
  book_xml_parser_support::FlushInlineTailAndDeferredStyle(p, p->ts);
  book_xml_parser_support::ForceHardPageBreak(p);
}

static void DocxBeginParagraph(DocxState *s) {
  s->in_p = true;
  s->in_ppr = false;
  s->style_id.clear();
  s->outline = -1;
  s->numbered = false;
  s->bullet_done = false;
  s->has_text = false;
  s->heading_text.clear();
  s->para_page = s->book ? s->book->GetPageCount() : 0;
  s->pending_space = false;
}

static void DocxEndParagraph(DocxState *s) {
  if (!s->in_p)
    return;
  s->in_p = false;
  s->in_ppr = false;
  if (!s->has_text)
    return; // empty paragraphs (spacers, bare page breaks) add no blank lines
  int level = -1;
  if (s->outline >= 0 && s->outline <= 8)
    level = ClampLevel(s->outline);
  else if (!s->style_id.empty())
    level = StyleHeadingLevel(*s->styles, s->style_id);
  if (level >= 0 && s->book)
    AddChapterAtPageIfUnique(s->book, s->para_page, s->heading_text, (u8)level);
  if (s->table_depth > 0)
    DocxEmitRaw(s, "\n", 1);
  else
    DocxEmitRaw(s, "\n\n", 2);
  s->pending_space = false;
}

static void docx_start(void *userdata, const char *el, const char **attr) {
  DocxState *s = (DocxState *)userdata;
  if (s->skip_depth > 0) {
    s->skip_depth++;
    return;
  }
  const char *local = XmlLocalName(el);
  if (DocxIsSkippedSubtree(local)) {
    s->skip_depth = 1;
    return;
  }
  if (!strcmp(local, "body")) {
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
      if (strlen(val) <= kDocxStyleStringMax)
        s->style_id = val;
    } else if (!strcmp(local, "outlineLvl") && val) {
      s->outline = atoi(val);
    } else if (!strcmp(local, "numPr")) {
      s->numbered = true;
    } else if (!strcmp(local, "numId") && val && !strcmp(val, "0")) {
      s->numbered = false; // numId 0 removes the paragraph from its list
    }
  } else if (!strcmp(local, "tbl")) {
    s->table_depth++;
  } else if (!strcmp(local, "t")) {
    const char *space = XmlAttr(attr, "space");
    s->in_t = true;
    s->t_preserve = space && !strcmp(space, "preserve");
    s->t_buf.clear();
  } else if (s->in_p && !strcmp(local, "tab")) {
    DocxBeginContent(s);
    DocxEmitRaw(s, "\t", 1);
    s->pending_space = false;
  } else if (s->in_p && !strcmp(local, "br")) {
    const char *type = XmlAttr(attr, "type");
    if (type && !strcmp(type, "page")) {
      DocxPageBreak(s);
    } else {
      DocxBeginContent(s);
      DocxEmitRaw(s, "\n", 1);
      s->pending_space = false;
    }
  } else if (s->in_p && !strcmp(local, "cr")) {
    DocxBeginContent(s);
    DocxEmitRaw(s, "\n", 1);
    s->pending_space = false;
  } else if (s->in_p && !strcmp(local, "noBreakHyphen")) {
    DocxBeginContent(s);
    DocxEmitRaw(s, "-", 1);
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
  if (!strcmp(local, "t") && s->in_t) {
    s->in_t = false;
    if (s->in_p)
      DocxEmitText(s, s->t_buf, s->t_preserve);
    s->t_buf.clear();
  } else if (!strcmp(local, "pPr")) {
    s->in_ppr = false;
  } else if (!strcmp(local, "p")) {
    DocxEndParagraph(s);
  } else if (!strcmp(local, "tbl")) {
    if (s->table_depth > 0)
      s->table_depth--;
    DocxEmitRaw(s, "\n", 1);
  } else if (!strcmp(local, "body")) {
    s->in_body = false;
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

u8 ParseDocxFile(Book *book, const char *path) {
  if (!book || !path)
    return BOOK_ERR_CORRUPT;

  unzFile uf = unzOpen(path);
  if (!uf)
    return BOOK_ERR_CORRUPT;

  // Absent or oversized styles.xml only costs heading detection by style name.
  StyleMap styles;
  if (OpenBoundedEntry(uf, "word/styles.xml", kDocxStylesMaxBytes)) {
    StylesState ss;
    ss.styles = &styles;
    ss.depth = 0;
    ss.style_depth = 0;
    ss.in_style_ppr = false;
    xml_parse_utils::XmlParserOptions so;
    so.start_element = styles_start;
    so.end_element = styles_end;
    so.user_data = &ss;
    xml_parse_utils::XmlParseResult sr =
        xml_parse_utils::ParseXmlZipEntry(uf, so, kDocxChunkBytes);
    unzCloseCurrentFile(uf);
    if (!sr.ok)
      styles.clear();
  }

  if (!OpenBoundedEntry(uf, "word/document.xml", kDocxDocumentMaxBytes)) {
    unzClose(uf);
    return BOOK_ERR_CORRUPT;
  }

  const BookParseDeps deps = BuildBookParseDeps(book);
  std::unique_ptr<parsedata_t> parsedata_owner(new (std::nothrow) parsedata_t);
  if (!parsedata_owner) {
    unzCloseCurrentFile(uf);
    unzClose(uf);
    return XML_ERROR_NO_MEMORY;
  }
  parsedata_t &parsedata = *parsedata_owner;
  parse_init(&parsedata);
  parsedata.reporter = deps.reporter;
  parsedata.ts = deps.ts;
  parsedata.prefs = deps.prefs;
  parsedata.book = book;

  parse_push(&parsedata, TAG_PRE);
  book->ClearChapters();
  book->ClearTocConfidence();

  DocxState state;
  state.parsedata = &parsedata;
  state.book = book;
  state.styles = &styles;
  state.skip_depth = 0;
  state.in_body = false;
  state.table_depth = 0;
  state.in_p = false;
  state.in_ppr = false;
  state.outline = -1;
  state.numbered = false;
  state.bullet_done = false;
  state.has_text = false;
  state.para_page = 0;
  state.in_t = false;
  state.t_preserve = false;
  state.pending_space = false;

  xml_parse_utils::XmlParserOptions options;
  options.start_element = docx_start;
  options.end_element = docx_end;
  options.character_data = docx_chardata;
  options.user_data = &state;
  xml_parse_utils::XmlParseResult result =
      xml_parse_utils::ParseXmlZipEntry(uf, options, kDocxChunkBytes);
  unzCloseCurrentFile(uf);
  unzClose(uf);

  bool ok = result.ok;
  if (!ok && parsedata.reporter)
    parsedata.reporter->PrintStatus(
        xml_parse_utils::FormatXmlParseError(result).c_str());
  parse_pop(&parsedata);

  if (!ok) {
    book->ClearChapters();
    book->ClearTocConfidence();
    return BOOK_ERR_CORRUPT;
  }

  FinalizePlainPage(&parsedata);
  SetNonEpubTocConfidence(book, true);
  return 0;
}

} // namespace docx_loader
