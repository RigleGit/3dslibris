#pragma once

class Book;
class Text;

#include <3ds/types.h>

namespace book_renderer {

// Renderer dispatch is selected once per DrawCurrentView call, outside
// glyph/pixel hot loops.
void DrawCurrentView(Book *book, Text *text);
void SetFixedLayoutViewportInteraction(Book *book, bool active);
void ResetFixedLayoutViewportForNavigation(Book *book);
bool ChangeFixedLayoutZoom(Book *book, int delta);
bool MoveFixedLayoutViewportToPreview(Book *book, int touch_x, int touch_y);
bool TranslateFixedLayoutViewport(Book *book, float dx, float dy);
bool JumpFixedLayoutChapter(Book *book, int delta);
bool HasPendingFixedLayoutDeferredWork(const Book *book);
bool PumpDeferredFixedLayoutWork(Book *book, u32 budget_ms);

} // namespace book_renderer
