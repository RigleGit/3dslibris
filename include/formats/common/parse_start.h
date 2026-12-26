#pragma once

#include "book/book_parse_deps.h"
#include "parse.h"

// Prepares a parser state to lay out a book from its first page. Page::Draw
// starts at the first baseline, so the paginator must start there too: a pen
// left at 0 fits lines on the first page that are then never drawn.
inline void StartParse(parsedata_t *data, Book *book,
                       const BookParseDeps &deps) {
  if (!data)
    return;
  parse_init(data);
  data->book = book;
  data->reporter = deps.reporter;
  data->ts = deps.ts;
  data->prefs = deps.prefs;
  if (deps.ts) {
    data->pen.x = deps.ts->margin.left;
    data->pen.y = deps.ts->margin.top + deps.ts->GetHeight();
  }
}
