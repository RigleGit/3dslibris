/*
    3dslibris - reflow_reader_input.h
    New 3DS reader module by Rigle.

    Summary:
    - Input handling for reflowable books (EPUB/FB2/MOBI/TXT etc.) in reading mode.
    - Extracted from reader/app_book.cpp HandleEventInBook reflowable branch.
*/

#pragma once

#include <stdint.h>

#include "reader/reader_controls.h"

class App;
class Book;
class Prefs;
class Text;
struct FrameInput;

namespace reflow_input {

// Called after HOME/sleep: an open footnote popup is redrawn on the next frame.
void OnAppletResumed();

// Handles all reflowable input for one event frame.
// Returns true if the display needs a status redraw.
bool HandleInBook(App &app, Book *book, Text *ts, Prefs *prefs,
                  const FrameInput &input, uint16_t *pagecurrent,
                  uint16_t *pagecount,
                  const ReaderControls &ctrl);

} // namespace reflow_input
