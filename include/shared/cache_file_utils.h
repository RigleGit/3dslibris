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
#include <ctime>
#include <string>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "shared/path_utils.h"
#include "shared/sd_space_monitor.h"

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

// Cache files currently held open by readers (main thread only). They, and
// the previous generation they may have become after a Publish, are never
// recycled underneath the reader.
inline std::vector<std::string> &OpenPaths() {
  static std::vector<std::string> paths;
  return paths;
}
inline void NoteOpen(const std::string &p) { OpenPaths().push_back(p); }
inline void NoteClosed(const std::string &p) {
  std::vector<std::string> &v = OpenPaths();
  for (size_t i = 0; i < v.size(); ++i)
    if (v[i] == p) {
      v.erase(v.begin() + i);
      return;
    }
}
inline bool IsHeldOpen(const std::string &p) {
  const std::vector<std::string> &v = OpenPaths();
  for (size_t i = 0; i < v.size(); ++i)
    if (v[i] == p || v[i] + ".bak" == p)
      return true;
  return false;
}

inline bool EndsWith(const std::string &s, const std::string &tail) {
  return s.size() >= tail.size() &&
         s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// Low-space reuse: renames a stale file of the same cache family (same
// directory and extension as `path`) to `temporary`, so a new cache reuses its
// clusters instead of allocating new ones. Prefers previous generations
// (*.ext.bak); otherwise the least recently modified cache that is big enough
// for the new one (sized like the family's cache held open by the reader, plus
// a quarter, or kRecycleMinBytes), else the largest. Never takes `path`,
// temporaries or files held open by a reader. While space is not short it also
// leaves the cache written last, so two books read in turn keep both; caches
// written in the same second, or with no date, all count as last. Returns the
// recycled file name
// (empty when nothing was recycled).
constexpr off_t kRecycleMinBytes = 256 * 1024;
inline std::string RecycleStale(const std::string &path,
                                const std::string &temporary) {
  const size_t slash = path.rfind('/');
  const size_t dot = path.rfind('.');
  if (slash == std::string::npos || dot == std::string::npos || dot < slash)
    return std::string();
  const std::string dir = path.substr(0, slash);
  const std::string ext = path.substr(dot);
  const std::string bak_ext = ext + ".bak";
  struct Candidate {
    std::string full;
    bool is_bak;
    time_t mtime;
    off_t size;
  };
  std::vector<Candidate> candidates;
  off_t held_size = 0;
  DIR *d = opendir(dir.c_str());
  if (!d)
    return std::string();
  while (struct dirent *e = readdir(d)) {
    const std::string name = e->d_name;
    const bool is_bak = EndsWith(name, bak_ext);
    if (!is_bak && !EndsWith(name, ext))
      continue;
    const std::string full = dir + "/" + name;
    struct stat info;
    // Plain stat() gives no modification time on the console.
    if (!paths::StatWithMtime(full.c_str(), &info) || !S_ISREG(info.st_mode))
      continue;
    if (IsHeldOpen(full)) {
      if (info.st_size > held_size)
        held_size = info.st_size;
      continue;
    }
    if (full == path || full == path + ".bak")
      continue;
    Candidate c = {full, is_bak, info.st_mtime, info.st_size};
    candidates.push_back(c);
  }
  closedir(d);
  if (!sd_space_monitor::SpaceIsShort()) {
    time_t newest = 0;
    for (const Candidate &c : candidates)
      if (!c.is_bak && c.mtime > newest)
        newest = c.mtime;
    for (size_t i = candidates.size(); i-- > 0;)
      if (!candidates[i].is_bak && candidates[i].mtime >= newest)
        candidates.erase(candidates.begin() + i);
  }
  const off_t wanted =
      held_size > 0 ? held_size + held_size / 4 : kRecycleMinBytes;
  int best = -1;
  // 1. A previous generation, the biggest one.
  for (size_t i = 0; i < candidates.size(); ++i)
    if (candidates[i].is_bak &&
        (best < 0 || candidates[i].size > candidates[best].size))
      best = (int)i;
  // 2. The oldest cache that is big enough.
  if (best < 0)
    for (size_t i = 0; i < candidates.size(); ++i)
      if (candidates[i].size >= wanted &&
          (best < 0 || candidates[i].mtime < candidates[best].mtime))
        best = (int)i;
  // 3. The largest cache.
  if (best < 0)
    for (size_t i = 0; i < candidates.size(); ++i)
      if (best < 0 || candidates[i].size > candidates[best].size)
        best = (int)i;
  if (best < 0 ||
      rename(candidates[best].full.c_str(), temporary.c_str()) != 0)
    return std::string();
  return candidates[best].full.substr(slash + 1);
}

// Opens the temporary for writing from offset 0 without freeing its clusters.
// A missing temporary is recycled from the previous generation (backup) when
// there is one, and, when `recycle_stale_for` names the final path (low space),
// from a stale cache of the same family (see RecycleStale). Returns NULL on
// failure. Contents past the written length are stale until Finish() truncates
// the file. `recycled_from`, when given, receives the stale file's name.
inline FILE *OpenTemporary(const std::string &temporary,
                           const std::string &backup,
                           const std::string &recycle_stale_for = std::string(),
                           std::string *recycled_from = NULL) {
  bool regular = true;
  const bool has_temp = Exists(temporary, &regular);
  if (has_temp && !regular)
    return NULL;
  bool recycled = has_temp;
  if (!has_temp) {
    bool backup_regular = false;
    if (Exists(backup, &backup_regular) && backup_regular &&
        !IsHeldOpen(backup) &&
        rename(backup.c_str(), temporary.c_str()) == 0)
      recycled = true;
  }
  if (!recycled && !recycle_stale_for.empty()) {
    const std::string from = RecycleStale(recycle_stale_for, temporary);
    if (!from.empty()) {
      recycled = true;
      if (recycled_from)
        *recycled_from = from;
    }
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
