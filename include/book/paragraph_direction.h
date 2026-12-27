/*
    3dslibris - paragraph_direction.h

    Text direction, decided once per paragraph; the right-to-left ones are
    marked in the page buffer. See bidi_line_order.h.
*/

#pragma once

#include <3ds.h>
#include <cstddef>

#include "book/page_search_data.h"

class Page;
struct parsedata_t;

namespace paragraph_direction {

enum Direction { UNDECIDED = 0, LEFT_TO_RIGHT, RIGHT_TO_LEFT };

// Reads more of the open paragraph. The first letter that has a direction of
// its own gives it to the whole paragraph; in a book written from the right,
// only a right-to-left letter does.
void NoteText(parsedata_t *p, const char *text, size_t len);

// For formats that state the direction.
void Set(parsedata_t *p, Direction direction);

// Closes the open paragraph and opens the next one. A paragraph of digits and
// signs alone follows the book's language.
void End(parsedata_t *p);

// Stores the page buffer, each line in the order it is drawn in.
void StorePage(Page *page, const u32 *buf, int len,
               const page_search::Events &events, u8 book_pixel_size);

} // namespace paragraph_direction
