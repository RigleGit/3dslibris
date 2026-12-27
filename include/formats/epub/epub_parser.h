#pragma once

#include <string>

class Book;

namespace epub_parser {

int ExtractCover(Book *book, const std::string &path);
int ResolveToc(Book *book, const std::string &path);

} // namespace epub_parser
