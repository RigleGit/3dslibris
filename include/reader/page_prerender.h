/*
    3dslibris - page_prerender.h
    New 3DS reader module by Rigle.

    Summary:
    - Main-thread idle pre-render of the next page (the glyph-prewarm target)
      into two spare RGB565 surfaces, so a page turn only copies finished
      pixels. One bounded Page::Draw per idle period, redirected through
      Text::screenleft/screenright; real surfaces, dirty state and text state
      are saved and restored around it.
    - Used only by book_nav::DrawPage when the full key matches; otherwise the
      normal draw runs. Debug builds with PRERENDER_VERIFY=1 also draw
      normally and compare both surfaces.
*/

#pragma once

class Book;
class IStatusReporter;
class Text;

namespace page_prerender {

// Draws `target` into the spare surfaces. Returns true when stored. Skips
// (false) on image pages, link focus, wide top, low memory, Old 3DS.
bool Render(IStatusReporter *reporter, Book *book, Text *ts, int target);
// Idle step after Render: converts one stored surface to the physical
// framebuffer layout (the blit's own conversion) so a hit skips it.
void ConvertStep(IStatusReporter *reporter, Text *ts);
// Installs the stored pixels for the current position when the key matches
// exactly; returns true when the caller must skip the normal draw.
bool TryUse(Book *book, Text *ts);
// Verify mode only: compares the stored pixels with the normal draw.
void AfterNormalDraw(Book *book, Text *ts);
// Forgets the stored result (keeps the buffers).
void Invalidate();
// Forgets the result and frees the buffers.
void Release();

} // namespace page_prerender
