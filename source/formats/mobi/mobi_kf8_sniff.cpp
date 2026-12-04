/*
    3dslibris - mobi_kf8_sniff.cpp

    Dependency-free KF8 detection, kept apart from mobi_kf8.cpp so that code
    which only needs the answer (page cache keys) links nothing else.
*/

#include "formats/mobi/mobi_kf8.h"

#include <stdio.h>
#include <string.h>

namespace mobi_kf8 {
namespace {
uint32_t ReadBE32(const unsigned char *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
} // namespace

bool IsKf8File(const char *path) {
  if (!path)
    return false;
  FILE *fp = fopen(path, "rb");
  if (!fp)
    return false;
  unsigned char head[86];
  bool kf8 = false;
  if (fread(head, 1, sizeof(head), fp) == sizeof(head)) {
    const uint32_t rec0 = ReadBE32(head + 78);
    unsigned char rec[40];
    if (rec0 >= sizeof(head) && fseek(fp, (long)rec0, SEEK_SET) == 0 &&
        fread(rec, 1, sizeof(rec), fp) == sizeof(rec))
      kf8 = memcmp(rec + 16, "MOBI", 4) == 0 && ReadBE32(rec + 36) == 8;
  }
  fclose(fp);
  return kf8;
}

} // namespace mobi_kf8
