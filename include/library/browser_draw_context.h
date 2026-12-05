#pragma once

#include <vector>

class Text;
class Book;
class Button;
namespace reading_stats { class Store; }

struct BrowserDrawContext {
    Text *ts;
    const std::vector<Book *> *books;
    Book *selected_book;
    const std::vector<Button *> *buttons;
    // Optional (may be null): library progress percentages and finished marks.
    const reading_stats::Store *stats;
};
