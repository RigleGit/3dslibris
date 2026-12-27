/*
    3dslibris - odt_loader.cpp

    OpenDocument Text parser extracted from book_io.cpp.
*/

#include "formats/common/book_error.h"
#include "formats/common/parse_start.h"
#include "formats/odt/odt_loader.h"

#include <stdio.h>
#include <string.h>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "book/book_parse_deps.h"
#include "book/page.h"
#include "book/book_xml.h"
#include "book/book_xml_css_style_utils.h"
#include "book/book_xml_parser_support.h"
#include "formats/common/xml_parse_utils.h"
#include "minizip/unzip.h"
#include "parse.h"
#include "shared/string_utils.h"
#include "shared/zip_buffered_open.h"

namespace {

static const size_t kOdtContentMaxBytes = 24 * 1024 * 1024;
static const size_t kOdtStylesMaxBytes = 4 * 1024 * 1024;
static const size_t kOdtStyleCountMax = 4096;
static const size_t kOdtStyleStringMax = 128;

static const char *XmlLocalName(const char *name) {
  if (!name)
    return "";
  const char *colon = strrchr(name, ':');
  return colon ? (colon + 1) : name;
}

static bool XmlAttrLocalNameEquals(const char *name, const char *needle) {
  if (!name || !needle)
    return false;
  if (!strcmp(name, needle))
    return true;
  const char *local = XmlLocalName(name);
  return !strcmp(local, needle);
}

static bool OdtIsParagraphTag(const char *local_name) {
  if (!local_name)
    return false;
  return !strcmp(local_name, "p") || !strcmp(local_name, "h") ||
         !strcmp(local_name, "list-item") || !strcmp(local_name, "table-row");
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

static void AddChapterIfUnique(Book *book, const std::string &title, u8 level) {
  if (!book)
    return;
  AddChapterAtPageIfUnique(book, book->GetPageCount(), title, level);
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

// What a paragraph style says about layout.
struct OdtStyle {
  std::string parent, align, writing_mode, language, country;
};

// The common styles (styles.xml) and the automatic ones of content.xml. The
// paragraph default style is kept under the empty name.
struct OdtStyles {
  std::map<std::string, OdtStyle> by_name;
  std::string current;
  bool in_style;
  // styles.xml has automatic styles of its own, for headers and footers, whose
  // names repeat the ones in content.xml.
  bool skip;
  OdtStyles() : in_style(false), skip(false) {}
};

static const char *OdtAttr(const char **attr, const char *local) {
  for (int i = 0; attr && attr[i]; i += 2) {
    if (XmlAttrLocalNameEquals(attr[i], local))
      return attr[i + 1];
  }
  return NULL;
}

static void OdtCopy(const char **attr, const char *name, std::string *out) {
  const char *value = OdtAttr(attr, name);
  if (value && strlen(value) <= kOdtStyleStringMax)
    *out = value;
}

static void OdtStyleStart(OdtStyles *s, const char *el, const char **attr) {
  if (!strcmp(el, "office:automatic-styles")) {
    s->skip = false;
    return;
  }
  if (s->skip)
    return;
  const bool is_default = !strcmp(el, "style:default-style");
  if (is_default || !strcmp(el, "style:style")) {
    const char *family = OdtAttr(attr, "family");
    const char *name = OdtAttr(attr, "name");
    s->in_style = family && !strcmp(family, "paragraph") &&
                  (is_default || (name && strlen(name) <= kOdtStyleStringMax &&
                                  s->by_name.size() < kOdtStyleCountMax));
    if (!s->in_style)
      return;
    s->current = is_default ? "" : name;
    OdtCopy(attr, "parent-style-name", &s->by_name[s->current].parent);
    return;
  }
  if (!s->in_style)
    return;
  OdtStyle &style = s->by_name[s->current];
  if (!strcmp(el, "style:paragraph-properties")) {
    OdtCopy(attr, "text-align", &style.align);
    OdtCopy(attr, "writing-mode", &style.writing_mode);
  } else if (!strcmp(el, "style:text-properties")) {
    // Not the Asian or complex-script variants, which share the local names.
    for (int i = 0; attr && attr[i]; i += 2) {
      if (!strcmp(attr[i], "fo:language"))
        style.language = attr[i + 1];
      else if (!strcmp(attr[i], "fo:country"))
        style.country = attr[i + 1];
    }
  }
}

static void OdtStyleEnd(OdtStyles *s, const char *el) {
  if (!strcmp(el, "style:style") || !strcmp(el, "style:default-style"))
    s->in_style = false;
}

static void styles_start(void *userdata, const char *el, const char **attr) {
  OdtStyles *s = (OdtStyles *)userdata;
  if (!strcmp(el, "office:styles"))
    s->skip = false;
  else if (strcmp(el, "office:automatic-styles"))
    OdtStyleStart(s, el, attr);
  else
    s->skip = true;
}

static void styles_end(void *userdata, const char *el) {
  OdtStyleEnd((OdtStyles *)userdata, el);
}

// A setting of the named style, its parents or the default style.
static std::string OdtSetting(const OdtStyles &styles, const std::string &name,
                              std::string OdtStyle::*field) {
  std::string cur = name;
  for (int hop = 0; hop < 8 && !cur.empty(); hop++) {
    std::map<std::string, OdtStyle>::const_iterator it =
        styles.by_name.find(cur);
    if (it == styles.by_name.end())
      break;
    if (!(it->second.*field).empty())
      return it->second.*field;
    cur = it->second.parent;
  }
  std::map<std::string, OdtStyle>::const_iterator def = styles.by_name.find("");
  return def == styles.by_name.end() ? std::string() : def->second.*field;
}

// CSS for the style's alignment, "" when it says nothing.
static const char *OdtAlignStyle(const OdtStyles &styles,
                                 const std::string &name) {
  const std::string align = OdtSetting(styles, name, &OdtStyle::align);
  if (align == "justify")
    return "text-align: justify";
  if (align == "center")
    return "text-align: center";
  if (align == "left")
    return "text-align: left";
  if (align == "right")
    return "text-align: right";
  if (align != "start" && align != "end")
    return "";
  const bool rtl =
      OdtSetting(styles, name, &OdtStyle::writing_mode).compare(0, 2, "rl") ==
      0;
  return (align == "start") != rtl ? "text-align: left" : "text-align: right";
}

// The language of the default style, else of "Standard", for hyphenation.
static std::string OdtLanguage(const OdtStyles &styles) {
  const char *names[2] = {"", "Standard"};
  for (int i = 0; i < 2; i++) {
    std::map<std::string, OdtStyle>::const_iterator it =
        styles.by_name.find(names[i]);
    if (it == styles.by_name.end())
      continue;
    const std::string &lang = it->second.language;
    if (lang.empty() || lang == "none" || lang == "zxx")
      continue;
    const std::string &country = it->second.country;
    return country.empty() || country == "none" ? lang : lang + "-" + country;
  }
  return std::string();
}

struct OdtParseState {
  parsedata_t *parsedata;
  OdtStyles styles;
  std::vector<std::string> paragraphs; // style names of the open p and h
  int table_depth;
  bool flow;            // a flow paragraph is open
  bool has_words;       // and holds text
  bool heading_aligned; // a centred or right-aligned heading
  Book *book;
  int depth;
  // Depth of the comment or tracked-changes element being skipped, else 0.
  int skip_depth;
  int office_text_depth;
  int heading_depth;
  int heading_level;
  std::string heading_text;
  bool pending_space;
};

static bool ParsedataEndsWhitespace(parsedata_t *p) {
  if (p && !p->inline_text_tail.empty()) {
    const char c = p->inline_text_tail[p->inline_text_tail.size() - 1];
    return c == ' ' || c == '\n' || c == '\r' || c == '\t';
  }
  if (!p || p->buflen <= 0)
    return true;
  const u32 c = parse_buffer_tail(p).last;
  return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

// A break, tab or block inside a heading separates words in its index title.
static void OdtHeadingSpace(OdtParseState *s) {
  if (s->heading_depth > 0 && !s->heading_text.empty() &&
      s->heading_text.back() != ' ')
    s->heading_text.push_back(' ');
}

static void OdtEmit(OdtParseState *s, const char *txt, int len) {
  if (!s || !s->parsedata || !txt || len <= 0)
    return;
  xml::book::chardata(s->parsedata, txt, len);
}

// Lays out the queued text: before the page count is read, and before the
// layout state is closed.
static void OdtFlush(OdtParseState *s) {
  parsedata_t *p = s ? s->parsedata : NULL;
  if (p && p->ts)
    book_xml_parser_support::FlushInlineTailAndDeferredStyle(p, p->ts);
}

static void OdtCloseFlow(OdtParseState *s) {
  if (!s->flow)
    return;
  s->flow = false;
  book_xml_parser_support::CloseFlowParagraph(s->parsedata, s->has_words);
}

// Body paragraphs are laid out like EPUB ones, from their first content on;
// headings and tables stay preformatted.
static void OdtBeginContent(OdtParseState *s) {
  if (s->flow || s->paragraphs.empty() || s->table_depth > 0 ||
      s->heading_depth > 0)
    return;
  OdtFlush(s);
  book_xml_parser_support::OpenFlowParagraph(
      s->parsedata, OdtAlignStyle(s->styles, s->paragraphs.back()));
  s->flow = true;
  s->has_words = false;
}

static void OdtBreakLine(OdtParseState *s) {
  if (s->flow)
    book_xml_parser_support::BreakFlowLine(s->parsedata);
  else
    OdtEmit(s, "\n", 1);
}

// Spaces that flow text would collapse, kept as no-break spaces.
static void OdtEmitSpaces(OdtParseState *s, int count, char preformatted) {
  std::string spaces;
  if (s->flow) {
    for (int i = 0; i < count; i++)
      spaces += "\xc2\xa0";
  } else {
    spaces.assign((size_t)count, preformatted);
  }
  OdtEmit(s, spaces.c_str(), (int)spaces.size());
}

static void OdtEmitParagraphBreak(OdtParseState *s) {
  if (!s)
    return;
  OdtEmit(s, "\n\n", 2);
  OdtFlush(s); // text direction is decided per paragraph
  s->pending_space = false;
}

static void odt_start(void *userdata, const char *el, const char **attr) {
  OdtParseState *s = (OdtParseState *)userdata;
  if (!s)
    return;
  s->depth++;
  if (s->skip_depth > 0)
    return;

  if (s->office_text_depth <= 0)
    OdtStyleStart(&s->styles, el, attr);

  if (!strcmp(el, "office:text")) {
    s->office_text_depth = s->depth;
    s->pending_space = false;
    return;
  }

  if (s->office_text_depth <= 0)
    return;

  // Comments and deleted text are not part of the book. Skipped whole, so the
  // paragraph around a comment is not interrupted.
  if (!strcmp(el, "office:annotation") ||
      !strcmp(el, "office:annotation-end") ||
      !strcmp(el, "text:tracked-changes")) {
    s->skip_depth = s->depth;
    return;
  }

  const char *local = XmlLocalName(el);
  if (!strcmp(local, "p") || !strcmp(local, "line-break") ||
      !strcmp(local, "tab") || !strcmp(local, "s") || !strcmp(local, "image"))
    OdtHeadingSpace(s);
  if (!strcmp(local, "p") || !strcmp(local, "h")) {
    OdtCloseFlow(s); // a note or text box interrupts the paragraph around it
    const char *name = OdtAttr(attr, "style-name");
    s->paragraphs.push_back(name ? name : "");
  }
  if (!strcmp(el, "table:table"))
    s->table_depth++;
  if (!strcmp(local, "line-break")) {
    OdtBeginContent(s);
    OdtBreakLine(s);
    s->pending_space = false;
    return;
  }
  if (!strcmp(local, "tab")) {
    OdtBeginContent(s);
    // A tab would stop the width measurement of an aligned heading.
    OdtEmitSpaces(s, s->flow || s->heading_aligned ? 4 : 1,
                  s->heading_aligned ? ' ' : '\t');
    s->pending_space = false;
    return;
  }
  if (!strcmp(local, "s")) {
    int count = 1;
    for (int i = 0; attr && attr[i]; i += 2) {
      if (!XmlAttrLocalNameEquals(attr[i], "c"))
        continue;
      int parsed = atoi(attr[i + 1] ? attr[i + 1] : "1");
      if (parsed > 0 && parsed < 64)
        count = parsed;
      break;
    }
    OdtBeginContent(s);
    OdtEmitSpaces(s, count, ' ');
    s->pending_space = false;
    return;
  }
  if (!strcmp(local, "image")) {
    OdtBeginContent(s);
    if (s->flow) {
      OdtFlush(s);
      if (s->parsedata->linebegan)
        OdtBreakLine(s);
      OdtEmit(s, "[illustration]", 14);
      OdtBreakLine(s);
      s->has_words = true;
    } else {
      OdtEmit(s, "\n[illustration]\n", 15);
    }
    s->pending_space = false;
    return;
  }
  if (!strcmp(local, "h")) {
    s->heading_depth++;
    s->heading_level = 0;
    s->heading_text.clear();
    for (int i = 0; attr && attr[i]; i += 2) {
      if (!XmlAttrLocalNameEquals(attr[i], "outline-level"))
        continue;
      int level = atoi(attr[i + 1] ? attr[i + 1] : "1");
      if (level < 1)
        level = 1;
      if (level > 7)
        level = 7;
      s->heading_level = level - 1;
      break;
    }
    if (s->table_depth == 0)
      s->heading_aligned = book_xml_parser_support::AlignPreformatted(
          s->parsedata, OdtAlignStyle(s->styles, s->paragraphs.back()));
  }
}

static void odt_chardata(void *userdata, const char *txt, int txtlen) {
  OdtParseState *s = (OdtParseState *)userdata;
  if (!s || s->office_text_depth <= 0 || s->skip_depth > 0 || !txt ||
      txtlen <= 0)
    return;

  static std::string out;
  out.clear();
  for (int i = 0; i < txtlen; i++) {
    unsigned char c = (unsigned char)txt[i];
    bool is_space = (c == ' ' || c == '\n' || c == '\r' || c == '\t');
    if (is_space) {
      s->pending_space = true;
      continue;
    }
    if (s->pending_space) {
      if (!ParsedataEndsWhitespace(s->parsedata) || !out.empty())
        out.push_back(' ');
      s->pending_space = false;
    }
    out.push_back((char)c);
  }
  if (!out.empty()) {
    OdtBeginContent(s);
    if (s->flow) {
      book_xml_parser_support::KeepRtlPreformatted(s->parsedata, out.data(),
                                                   out.size());
      s->has_words = true;
    }
    OdtEmit(s, out.c_str(), (int)out.size());
  }
  // out carries the spaces of the source: add none between its pieces.
  if (s->heading_depth > 0)
    s->heading_text += out;
}

static void odt_end(void *userdata, const char *el) {
  OdtParseState *s = (OdtParseState *)userdata;
  if (!s)
    return;
  if (s->skip_depth > 0) {
    if (s->depth == s->skip_depth)
      s->skip_depth = 0;
    s->depth--;
    return;
  }

  const char *local = XmlLocalName(el);
  if (s->office_text_depth > 0 && !strcmp(local, "p"))
    OdtHeadingSpace(s);
  if (s->office_text_depth > 0 && !strcmp(local, "h") && s->heading_depth > 0) {
    s->heading_depth--;
    if (s->heading_depth == 0 && s->book) {
      OdtFlush(s);
      AddChapterIfUnique(s->book, s->heading_text, (u8)s->heading_level);
      s->heading_text.clear();
      s->heading_level = 0;
    }
  }
  if (s->office_text_depth <= 0)
    OdtStyleEnd(&s->styles, el);
  else if (OdtIsParagraphTag(local)) {
    if (s->flow && (!strcmp(local, "p") || !strcmp(local, "h"))) {
      OdtCloseFlow(s);
      s->pending_space = false;
    } else {
      OdtEmitParagraphBreak(s);
    }
    if (s->heading_aligned && !strcmp(local, "h")) {
      s->heading_aligned = false;
      book_xml_parser_support::EndPreformattedAlign(s->parsedata);
    }
  }
  if (s->office_text_depth > 0 && !s->paragraphs.empty() &&
      (!strcmp(local, "p") || !strcmp(local, "h")))
    s->paragraphs.pop_back();
  if (!strcmp(el, "table:table") && s->table_depth > 0)
    s->table_depth--;

  if (s->office_text_depth > 0 && s->depth == s->office_text_depth &&
      !strcmp(el, "office:text")) {
    s->office_text_depth = 0;
    s->pending_space = false;
  }
  s->depth--;
}

static bool ReadZipEntryToStringLimited(unzFile uf, const char *entry_name,
                                        std::string *out, size_t max_bytes) {
  if (!uf || !entry_name || !out)
    return false;
  out->clear();

  if (unzLocateFile(uf, entry_name, 2) != UNZ_OK)
    return false;
  if (unzOpenCurrentFile(uf) != UNZ_OK)
    return false;

  char buf[8192];
  int n = 0;
  bool ok = true;
  while ((n = unzReadCurrentFile(uf, buf, sizeof(buf))) > 0) {
    if (out->size() + (size_t)n > max_bytes) {
      ok = false;
      break;
    }
    out->append(buf, n);
  }
  if (n < 0)
    ok = false;
  unzCloseCurrentFile(uf);
  return ok;
}

} // namespace

namespace odt_loader {

u8 ParseOdtFile(Book *book, const char *path) {
  if (!book || !path)
    return BOOK_ERR_CORRUPT;

  unzFile uf = zip_buffered_open::Open(path);
  if (!uf)
    return BOOK_ERR_CORRUPT;

  std::string content_xml;
  bool loaded = ReadZipEntryToStringLimited(uf, "content.xml", &content_xml,
                                            kOdtContentMaxBytes);
  std::string styles_xml; // optional: without it, only content.xml's styles
  if (!ReadZipEntryToStringLimited(uf, "styles.xml", &styles_xml,
                                   kOdtStylesMaxBytes))
    styles_xml.clear();
  unzClose(uf);
  if (!loaded || content_xml.empty())
    return BOOK_ERR_CORRUPT;

  const BookParseDeps deps = BuildBookParseDeps(book);
  std::unique_ptr<parsedata_t> parsedata_owner(new (std::nothrow) parsedata_t);
  if (!parsedata_owner)
    return XML_ERROR_NO_MEMORY;
  parsedata_t &parsedata = *parsedata_owner;
  StartParse(&parsedata, book, deps);

  // Adjacent spans of one paragraph wrap as one text, like EPUB inline text.
  parsedata.coalesce_text_segments = true;
  // Preformatted (headings, tables) except inside the flow paragraphs. Not
  // TAG_PRE, which would rule out hyphenation in those.
  parse_push(&parsedata, TAG_UNKNOWN);
  parsedata.elements[0].white_space =
      (u8)book_xml_css_style_utils::WhiteSpaceMode::PreWrap + 1;
  book->ClearChapters();
  book->ClearTocConfidence();

  OdtParseState odt_state;
  odt_state.parsedata = &parsedata;
  odt_state.book = book;
  odt_state.depth = 0;
  odt_state.skip_depth = 0;
  odt_state.office_text_depth = 0;
  odt_state.heading_depth = 0;
  odt_state.heading_level = 0;
  odt_state.heading_text.clear();
  odt_state.pending_space = false;
  odt_state.table_depth = 0;
  odt_state.flow = false;
  odt_state.has_words = false;
  odt_state.heading_aligned = false;

  if (!styles_xml.empty()) {
    xml_parse_utils::XmlParserOptions style_options;
    style_options.start_element = styles_start;
    style_options.end_element = styles_end;
    style_options.user_data = &odt_state.styles;
    if (!xml_parse_utils::ParseXmlString(styles_xml, style_options).ok)
      odt_state.styles = OdtStyles();
    odt_state.styles.in_style = odt_state.styles.skip = false;
    std::string().swap(styles_xml);
  }
  const std::string language = OdtLanguage(odt_state.styles);
  if (!language.empty())
    book->SetLanguage(language);

  xml_parse_utils::XmlParserOptions options;
  options.start_element = odt_start;
  options.end_element = odt_end;
  options.character_data = odt_chardata;
  options.user_data = &odt_state;
  xml_parse_utils::XmlParseResult parse_result =
      xml_parse_utils::ParseXmlString(content_xml, options);
  bool ok = parse_result.ok;
  if (!ok && parsedata.reporter)
    parsedata.reporter->PrintStatus(
        xml_parse_utils::FormatXmlParseError(parse_result).c_str());
  OdtCloseFlow(&odt_state); // a broken file can stop inside a paragraph
  OdtFlush(&odt_state);
  parse_pop(&parsedata);

  if (!ok)
    return parse_result.error_code == XML_ERROR_NO_MEMORY ? XML_ERROR_NO_MEMORY
                                                          : BOOK_ERR_CORRUPT;

  FinalizePlainPage(&parsedata);
  SetNonEpubTocConfidence(book, true);
  return 0;
}

} // namespace odt_loader
