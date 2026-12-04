/*
    3dslibris - docx_loader.h

    DOCX (WordprocessingML) reflowable text loader, modelled on odt_loader.
*/

#pragma once

#include "book/book.h"

namespace docx_loader {

u8 ParseDocxFile(Book *book, const char *path);

} // namespace docx_loader
