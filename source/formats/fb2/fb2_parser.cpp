#include "formats/fb2/fb2_parser.h"

#include "formats/fb2/fb2.h"

namespace fb2_parser {

int ExtractCover(Book *book, const std::string &path) {
  return fb2_extract_cover(book, path);
}

} // namespace fb2_parser
