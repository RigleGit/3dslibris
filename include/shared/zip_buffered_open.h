#pragma once
// Opens a zip archive for reading through a FILE with a large stdio buffer.
// newlib's default buffer is 1 KiB, so minizip's 16 KiB reads of a big entry
// (a comic page) turn into many small SD reads.
#include <cstdio>

#include "minizip/ioapi.h"
#include "minizip/unzip.h"

namespace zip_buffered_open {
static const size_t kReadBufferBytes = 64 * 1024;

inline voidpf ZCALLBACK OpenFile(voidpf, const char *filename, int mode) {
  if ((mode & ZLIB_FILEFUNC_MODE_READWRITEFILTER) != ZLIB_FILEFUNC_MODE_READ)
    return NULL;
  FILE *f = fopen(filename, "rb");
  if (f)
    setvbuf(f, NULL, _IOFBF, kReadBufferBytes); // Best effort.
  return f;
}

inline unzFile Open(const char *path) {
  zlib_filefunc_def def;
  fill_fopen_filefunc(&def);
  def.zopen_file = OpenFile;
  return unzOpen2(path, &def);
}
} // namespace zip_buffered_open
