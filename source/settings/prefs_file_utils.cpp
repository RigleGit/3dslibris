#include "settings/prefs_file_utils.h"
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>

namespace prefs_file_utils {
FILE *OpenForRead(const std::string &path, const std::string &backup) {
  FILE *fp = fopen(path.c_str(), "rb");
  if (!fp && errno == ENOENT)
    fp = fopen(backup.c_str(), "rb");
  return fp;
}

bool Commit(FILE *fp, const std::string &path, const std::string &temporary,
            const std::string &backup) {
  if (!fp)
    return false;
  bool ok = ferror(fp) == 0;
  if (fflush(fp) != 0)
    ok = false;
  if (fclose(fp) != 0)
    ok = false;
  if (!ok) {
    remove(temporary.c_str());
    return false;
  }

  struct stat info;
  const bool had_current = stat(path.c_str(), &info) == 0;
  if (!had_current && errno != ENOENT)
    return false;
  if (had_current && !S_ISREG(info.st_mode))
    return false;
  if (had_current) {
    // Rename onto an existing file is not supported by every SD backend.
    // Preserve the current file before installing the completed temporary.
    if (remove(backup.c_str()) != 0 && errno != ENOENT)
      return false;
    if (rename(path.c_str(), backup.c_str()) != 0)
      return false;
  }
  if (rename(temporary.c_str(), path.c_str()) != 0) {
    if (had_current)
      rename(backup.c_str(), path.c_str());
    // If rollback fails, OpenForRead can still recover the backup.
    return false;
  }
  return true;
}

namespace {
bool Exists(const std::string &p, bool *regular) {
  struct stat info;
  if (stat(p.c_str(), &info) != 0)
    return false;
  *regular = S_ISREG(info.st_mode);
  return true;
}
}

bool CommitBytes(const char *data, size_t length, const std::string &path,
                 const std::string &temporary, const std::string &spare,
                 const std::string &backup) {
  if (!data && length)
    return false;
  bool cur_reg = false, bak_reg = false, tmp_reg = false, spare_reg = false;
  const bool had_current = Exists(path, &cur_reg);
  const bool had_backup = Exists(backup, &bak_reg);
  if ((had_current && !cur_reg) || (had_backup && !bak_reg))
    return false;
  // Leftover spare from an interrupted rotation: recycle it as the temporary.
  const bool has_temp = Exists(temporary, &tmp_reg);
  if (has_temp && !tmp_reg)
    return false;
  if (Exists(spare, &spare_reg)) {
    if (!spare_reg)
      return false;
    if (has_temp)
      remove(spare.c_str());
    else
      rename(spare.c_str(), temporary.c_str());
  }

  // Reuse the temporary's clusters: overwrite in place, then trim to length.
  FILE *fp = fopen(temporary.c_str(), "r+b");
  if (!fp)
    fp = fopen(temporary.c_str(), "wb");
  if (!fp)
    return false;
  bool ok = length == 0 || fwrite(data, 1, length, fp) == length;
  if (fflush(fp) != 0)
    ok = false;
  if (ok && ftruncate(fileno(fp), (off_t)length) != 0)
    ok = false;
  if (fclose(fp) != 0)
    ok = false;
  if (!ok) {
    remove(temporary.c_str());
    return false;
  }

  // Renames only: either current or backup always holds a complete file.
  // Without a current file the existing backup is kept as is.
  const bool rotate_backup = had_current && had_backup;
  if (rotate_backup && rename(backup.c_str(), spare.c_str()) != 0)
    return false;
  if (had_current && rename(path.c_str(), backup.c_str()) != 0) {
    if (rotate_backup)
      rename(spare.c_str(), backup.c_str());
    return false;
  }
  if (rename(temporary.c_str(), path.c_str()) != 0) {
    if (had_current) {
      rename(backup.c_str(), path.c_str());
      if (rotate_backup)
        rename(spare.c_str(), backup.c_str());
    }
    // If rollback fails, OpenForRead can still recover the backup.
    return false;
  }
  // The old backup's clusters become the next temporary.
  if (rotate_backup)
    rename(spare.c_str(), temporary.c_str());
  return true;
}
}
