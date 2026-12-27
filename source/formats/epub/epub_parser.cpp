#include "formats/epub/epub_parser.h"
#include "formats/epub/epub.h"

namespace epub_parser {

int ExtractCover(Book *book, const std::string &path) {
  return epub_extract_cover(book, path);
}

int ResolveToc(Book *book, const std::string &path) {
  return epub_resolve_toc(book, path);
}

} // namespace epub_parser
