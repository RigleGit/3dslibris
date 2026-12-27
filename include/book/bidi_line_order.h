/*
    3dslibris - bidi_line_order.h

    The paginator lays text out in reading order. Before a page is stored its
    lines are put in the order they are drawn in (UAX#9 L2 and L4), style
    tokens included. TEXT_PARAGRAPH_RTL and TEXT_PARAGRAPH_LTR give each line
    its base direction.
*/

#pragma once

#include <3ds.h>
#include <vector>

#include "book/page_search_data.h"

namespace bidi_line_order {

// False, with nothing written, when the page has nothing right-to-left.
bool Apply(const u32 *buf, int len, const page_search::Events &events,
           u32 book_pixel_size, std::vector<u32> *out,
           page_search::Events *out_events);

} // namespace bidi_line_order
