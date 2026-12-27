#pragma once

#include "book/book_parse_deps.h"

class Book;

namespace xml_book_parser {

u8 ParseXmlBookFile(Book *book, const char *path, bool fulltext,
                    const BookParseDeps &deps);

} // namespace xml_book_parser
