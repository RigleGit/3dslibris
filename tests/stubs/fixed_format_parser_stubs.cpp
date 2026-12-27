/*
 * Stubs for format parsers not exercised by the integration test.
 * book_parser.cpp references all parsers in its dispatch table, so the
 * linker needs every symbol defined even when we only test TXT/FB2/RTF.
 */
#include "formats/cbz/cbz_parser.h"
#include "formats/mobi/mobi_parser.h"
#include "formats/docx/docx_parser.h"
#include "formats/djvu/djvu_parser.h"
#include "formats/odt/odt_parser.h"
#include "formats/pdf/pdf_parser.h"
#include <string>

#ifndef DSLIBRIS_REAL_MOBI_TEST
namespace mobi_parser {
u8 ParseFile(Book *, const char *, const Hooks &) { return 1; }
u8 Parse(Book *, const char *) { return 1; }
int ExtractCover(Book *, const std::string &) { return -1; }
} // namespace mobi_parser
#endif

#ifndef DSLIBRIS_REAL_ODT_TEST
namespace odt_parser {
uint8_t Parse(Book *, const char *) { return 1; }
} // namespace odt_parser
#endif

#ifndef DSLIBRIS_REAL_DOCX_TEST
namespace docx_parser {
uint8_t Parse(Book *, const char *) { return 1; }
} // namespace docx_parser
#endif

// The path the app last handed to the MuPDF parser.
std::string g_stub_pdf_parse_path;

namespace pdf_parser {
uint8_t Parse(Book *, const char *path) {
  g_stub_pdf_parse_path = path;
  return 1;
}
uint8_t Index(Book *, const char *) { return 1; }
int ExtractCover(Book *, const std::string &) { return -1; }
} // namespace pdf_parser

#ifndef DSLIBRIS_REAL_CBZ_TEST
namespace cbz_parser {
uint8_t Parse(Book *, const char *) { return 1; }
uint8_t Index(Book *, const char *) { return 1; }
int ExtractCover(Book *, const std::string &) { return -1; }
} // namespace cbz_parser

#endif

#ifndef DSLIBRIS_REAL_DJVU_TEST
namespace djvu_parser {
uint8_t Parse(Book *, const char *) { return 1; }
int ExtractCover(Book *, const std::string &) { return -1; }
} // namespace djvu_parser
#endif
