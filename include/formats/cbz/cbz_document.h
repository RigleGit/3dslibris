#pragma once

#include <stdint.h>
#include <string>

class Book;
struct CbzBitmap;

uint8_t ParseCbzFile(Book *book, const char *path);
uint8_t IndexCbzMetadata(Book *book, const char *path);
int cbz_extract_cover(Book *book, const std::string &cbzpath);
// Scales `bitmap` to the browser thumbnail box and stores it as the book cover.
bool AssignCoverFromCbzBitmap(Book *book, const CbzBitmap &bitmap);
