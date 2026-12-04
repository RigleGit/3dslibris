#include "formats/cbz/cbz_parser.h"

#include "formats/cbz/cbz_document.h"
#include "formats/djvu/djvu_parser.h"
#include "shared/book_ext_utils.h"

namespace cbz_parser {

uint8_t Parse(Book *book, const char *path) {
  return ParseCbzFile(book, path);
}

uint8_t Index(Book *book, const char *path) {
  return IndexCbzMetadata(book, path);
}

int ExtractCover(Book *book, const std::string &path) {
  // DjVu books share the CBZ format id (and thus the library/cover jobs).
  if (book_ext_utils::IsDjvu(path.c_str()))
    return djvu_parser::ExtractCover(book, path);
  return cbz_extract_cover(book, path);
}

} // namespace cbz_parser