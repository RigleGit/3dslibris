#include "formats/docx/docx_parser.h"

#include "formats/docx/docx_loader.h"

namespace docx_parser {

uint8_t Parse(Book *book, const char *path) {
  return docx_loader::ParseDocxFile(book, path);
}

} // namespace docx_parser
