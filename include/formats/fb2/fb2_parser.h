#pragma once

#include <string>

class Book;

namespace fb2_parser {

// An FB2 is a single document. Its links and anchors ("#id") are stored under
// this name, as EPUB does with the path of each of its documents.
static const char kDocPath[] = "book.fb2";

int ExtractCover(Book *book, const std::string &path);

} // namespace fb2_parser
