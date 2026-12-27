/*
    3dslibris - book_xml_anchor_handler.cpp

    Anchor/link handler extracted from book_xml_parser.cpp.

    Handles <a>/<href> start/end events: resolves internal hrefs, registers
    them with the book, and emits TEXT_LINK_START/END tokens into the page buffer.
*/

#include "book/book_xml_screen_advance.h"
#include "shared/string_utils.h"
#include "book/book_xml_anchor_handler.h"
#include "book/book.h"
#include "book/book_xml_inline_state.h"
#include "parse.h"
#include "reader/footnote_utils.h"
#include "reader/inline_link_utils.h"

#include <cctype>
#include <string.h>
#include <string>

namespace {

static bool PathLooksLikeTocDoc(const std::string &path) {
  if (path.empty())
    return false;
  std::string lower = path;
  for (size_t i = 0; i < lower.size(); i++)
    lower[i] = (char)tolower((unsigned char)lower[i]);
  return lower.find("toc") != std::string::npos ||
         lower.find("indice") != std::string::npos ||
         lower.find("index") != std::string::npos ||
         lower.find("contents") != std::string::npos ||
         lower.find("contenido") != std::string::npos ||
         lower.find("nav") != std::string::npos;
}

static bool DocLooksLikeTocDoc(const parsedata_t *p) {
  if (!p)
    return false;
  return PathLooksLikeTocDoc(p->docpath) ||
         PathLooksLikeTocDoc(p->doc_title) ||
         PathLooksLikeTocDoc(p->doc_heading);
}

} // namespace

void HandleAnchorStart(parsedata_t *p, const char **attr) {
  parse_push(p, TAG_ANCHOR);
  const u8 current = (u8)(p->stacksize - 1);
  p->elements[current].link_active = false;
  p->elements[current].link_href_id = 0;
  if (book_xml_inline_state::HasActiveStackHiddenStyle(p))
    return;
  const char *href = NULL;
  for (int i = 0; attr && attr[i]; i += 2) {
    if (XmlNameMatches(attr[i], "href")) {
      href = attr[i + 1];
      break;
    }
  }
  const std::string resolved_href =
      (href && *href)
          ? inline_link_utils::ResolveInternalHref(p->docpath, href)
          : std::string();
  if (!resolved_href.empty() && p->book) {
    // Note references carry a marker so the reader can show them as a popup.
    const u16 href_id = p->book->RegisterInlineLinkHref(
        footnote_utils::AttrsMarkNoteRef(attr)
            ? footnote_utils::MarkNoteHref(resolved_href)
            : resolved_href);
    if (href_id != 0) {
      p->elements[current].link_active = true;
      p->elements[current].link_href_id = href_id;
      parse_append_page_byte(p, TEXT_LINK_START);
      parse_append_page_byte(p, (u32)href_id);
    }
  }
}

void HandleAnchorEnd(parsedata_t *p, const AnchorHandlerFns &fns) {
  if (p->stacksize > 0) {
    const u8 current = (u8)(p->stacksize - 1);
    if (p->elements[current].link_active && p->elements[current].link_href_id != 0)
      parse_append_page_byte(p, TEXT_LINK_END);
  }
  // TOC/Nav documents are dense anchor lists; force line breaks for readability.
  if (DocLooksLikeTocDoc(p) && book_xml_screen_advance::IsMidLine(p)) {
    fns.linefeed(p);
  }
}
