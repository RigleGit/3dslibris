#pragma once
// In-place rewrite helpers for cache files. On a nearly full FAT32 card every
// write that allocates clusters can stall for seconds, so a rewrite reuses the
// clusters of the previous generation instead of removing and recreating files.
//
// Layout: path (published), path.bak (previous generation), path.tmp (being
// written). The temporary is only renamed over the published name after it is
// complete, so readers never see a partial file.
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace cache_file_utils {
// Single switch for the unmeasured pre-allocation experiment. When enabled a
// brand-new temporary is grown to kReserveBytes with one ftruncate before the
// first write; Finish trims it to the real length. Compare with the
// "CACHE PROBE" lines (sdmc:/3ds/3dslibris/cacheprobe) before enabling.
constexpr bool kReserveNewFiles = false;
constexpr size_t kReserveBytes = 256 * 1024;

inline bool Exists(const std::string &p, bool *regular = NULL) {
  struct stat info;
  if (stat(p.c_str(), &info) != 0)
    return false;
  if (regular)
    *regular = S_ISREG(info.st_mode);
  return true;
}

// Opens the temporary for writing from offset 0 without freeing its clusters.
// A missing temporary is recycled from the previous generation (backup) when
// there is one. Returns NULL on failure. Contents past the written length are
// stale until Finish() truncates the file.
inline FILE *OpenTemporary(const std::string &temporary,
                           const std::string &backup) {
  bool regular = true;
  const bool has_temp = Exists(temporary, &regular);
  if (has_temp && !regular)
    return NULL;
  bool recycled = has_temp;
  if (!has_temp) {
    bool backup_regular = false;
    if (Exists(backup, &backup_regular) && backup_regular &&
        rename(backup.c_str(), temporary.c_str()) == 0)
      recycled = true;
  }
  FILE *fp = recycled ? fopen(temporary.c_str(), "r+b") : NULL;
  if (!fp) {
    fp = fopen(temporary.c_str(), "wb");
    recycled = false;
  }
  if (fp && !recycled && kReserveNewFiles)
    (void)ftruncate(fileno(fp), (off_t)kReserveBytes); // Best effort.
  return fp;
}

// Flushes, trims to the final length and closes. False on any failure; the
// temporary is then removed so it is never mistaken for a recyclable file.
inline bool Finish(FILE *fp, const std::string &temporary, uint64_t length) {
  if (!fp)
    return false;
  bool ok = ferror(fp) == 0 && fflush(fp) == 0 &&
            ftruncate(fileno(fp), (off_t)length) == 0;
  if (fclose(fp) != 0)
    ok = false;
  if (!ok)
    remove(temporary.c_str());
  return ok;
}

// Rotates: path -> backup, temporary -> path. The old backup is only removed
// when it still exists (the temporary was not recycled from it). The previous
// generation stays as the backup and becomes the next temporary.
inline bool Publish(const std::string &path, const std::string &temporary,
                    const std::string &backup) {
  bool path_regular = true;
  const bool previous = Exists(path, &path_regular);
  if (previous && !path_regular)
    return false;
  if (previous) {
    bool backup_regular = true;
    if (Exists(backup, &backup_regular) &&
        (!backup_regular || remove(backup.c_str()) != 0))
      return false;
    if (rename(path.c_str(), backup.c_str()) != 0)
      return false;
  }
  if (rename(temporary.c_str(), path.c_str()) != 0) {
    if (previous)
      rename(backup.c_str(), path.c_str());
    return false;
  }
  return true;
}
} // namespace cache_file_utils
