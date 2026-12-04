#pragma once

#include <stdint.h>

class Book;

namespace docx_parser {

uint8_t Parse(Book *book, const char *path);

} // namespace docx_parser
