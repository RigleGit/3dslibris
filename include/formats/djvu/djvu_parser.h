// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <stdint.h>
#include <string>

class Book;

namespace djvu_parser {

// Opens a bundled DjVu document as a fixed-layout book (shares the CBZ viewer).
uint8_t Parse(Book *book, const char *path);
// Cover = first page rendered at thumbnail size.
int ExtractCover(Book *book, const std::string &path);

} // namespace djvu_parser
