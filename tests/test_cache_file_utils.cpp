#include "shared/cache_file_utils.h"
#include "shared/sd_space_monitor.h"
#include <cassert>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <sys/time.h>
#include <vector>

using namespace cache_file_utils;

static std::string Slurp(const std::string &path) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f)
    return "<missing>";
  std::string out;
  char b[4096];
  size_t n;
  while ((n = fread(b, 1, sizeof(b), f)) > 0)
    out.append(b, n);
  fclose(f);
  return out;
}

static bool Save(const std::string &path, const std::string &payload) {
  const std::string temp = path + ".tmp", backup = path + ".bak";
  FILE *fp = OpenTemporary(temp, backup);
  if (!fp)
    return false;
  if (fwrite(payload.data(), 1, payload.size(), fp) != payload.size()) {
    fclose(fp);
    remove(temp.c_str());
    return false;
  }
  return Finish(fp, temp, payload.size()) && Publish(path, temp, backup);
}

int main() {
  const char *tmp = getenv("TMPDIR");
  std::string pattern = std::string(tmp ? tmp : "/tmp") + "/3dslibris-cachefile-XXXXXX";
  std::vector<char> storage(pattern.begin(), pattern.end());
  storage.push_back(0);
  assert(mkdtemp(storage.data()));
  const std::string dir = storage.data(), path = dir + "/book.cache",
                    temp = path + ".tmp", backup = path + ".bak";

  // First save creates the published file only.
  assert(Save(path, std::string(1000, 'a')));
  assert(Slurp(path) == std::string(1000, 'a'));
  assert(!Exists(temp));

  // Grow: the previous generation is kept as backup.
  assert(Save(path, std::string(5000, 'b')));
  assert(Slurp(path) == std::string(5000, 'b'));
  assert(Slurp(backup) == std::string(1000, 'a'));

  // Shrink: the recycled file (old, longer content) is trimmed to the end.
  assert(Save(path, std::string(300, 'c')));
  assert(Slurp(path) == std::string(300, 'c'));
  assert(Slurp(backup) == std::string(5000, 'b'));
  struct stat info;
  assert(stat(path.c_str(), &info) == 0 && info.st_size == 300);

  // The recycled temporary reuses the backup's inode (in-place rewrite).
  assert(stat(backup.c_str(), &info) == 0);
  const ino_t backup_inode = info.st_ino;
  assert(Save(path, std::string(2000, 'd')));
  assert(stat(path.c_str(), &info) == 0 && info.st_ino == backup_inode);
  assert(Slurp(path) == std::string(2000, 'd'));
  assert(Slurp(backup) == std::string(300, 'c'));

  // A failed write must leave the published cache valid and untouched.
  FILE *fp = OpenTemporary(temp, backup);
  assert(fp);
  fwrite("partial", 1, 7, fp);
  fclose(fp); // Interrupted: neither finished nor published.
  assert(Slurp(path) == std::string(2000, 'd'));
  // A stale temporary from the interrupted write is reused, then trimmed.
  assert(Save(path, std::string(10, 'e')));
  assert(Slurp(path) == std::string(10, 'e'));
  assert(Slurp(backup) == std::string(2000, 'd'));

  // Finish failure (read-only stream) removes the temporary, keeps the cache.
  fp = OpenTemporary(temp, backup);
  assert(fp);
  fclose(fp);
  fp = fopen(temp.c_str(), "rb");
  assert(fp);
  fputs("x", fp); // Write on a read stream sets the error flag.
  assert(!Finish(fp, temp, 1));
  assert(!Exists(temp));
  assert(Slurp(path) == std::string(10, 'e'));

  // Publish refuses a non-regular destination and keeps it.
  assert(remove(path.c_str()) == 0 && mkdir(path.c_str(), 0700) == 0);
  assert(!Save(path, "refused"));
  assert(Exists(path));
  assert(rmdir(path.c_str()) == 0);

  // Missing published file but a stale backup: the save still succeeds.
  assert(Save(path, "fresh"));
  assert(Slurp(path) == "fresh");

  remove(path.c_str());
  remove(temp.c_str());
  remove(backup.c_str());
  rmdir(dir.c_str());
  // Low-space recycle: a new cache reuses a stale file of the same family.
  {
    std::vector<char> fam_storage(pattern.begin(), pattern.end());
    fam_storage.push_back(0);
    assert(mkdtemp(fam_storage.data()));
    const std::string fam = fam_storage.data();
    auto put = [](const std::string &p, const std::string &v, time_t mtime) {
      FILE *f = fopen(p.c_str(), "wb");
      fwrite(v.data(), 1, v.size(), f);
      fclose(f);
      struct timeval tv[2] = {{mtime, 0}, {mtime, 0}};
      utimes(p.c_str(), tv);
    };
    put(fam + "/old.epc", std::string(6000, 'o'), 1000);
    put(fam + "/tiny.epc", std::string(100, 't'), 5); // oldest, too small
    put(fam + "/newer.epc", std::string(4000, 'n'), 2000);
    put(fam + "/held.epc", std::string(4000, 'h'), 10);
    put(fam + "/other.mpc", std::string(4000, 'm'), 1);
    NoteOpen(fam + "/held.epc");
    const std::string target = fam + "/new.epc";
    std::string from;
    FILE *fp = OpenTemporary(target + ".tmp", target + ".bak", target, &from);
    // Oldest big enough for a cache like the held one (+25 %), same
    // extension, not held open.
    assert(fp && from == "old.epc");
    assert(!Exists(fam + "/old.epc") && Exists(fam + "/held.epc") &&
           Exists(fam + "/other.mpc"));
    fwrite("xyz", 1, 3, fp);
    assert(Finish(fp, target + ".tmp", 3) &&
           Publish(target, target + ".tmp", target + ".bak"));
    assert(Slurp(target) == "xyz");

    // A previous generation (.bak) is preferred over a published cache.
    put(fam + "/newer.epc.bak", std::string(100, 'b'), 5000);
    const std::string target2 = fam + "/second.epc";
    from.clear();
    fp = OpenTemporary(target2 + ".tmp", target2 + ".bak", target2, &from);
    assert(fp && from == "newer.epc.bak");
    fclose(fp);

    // Without the low-space path nothing is recycled.
    const std::string target3 = fam + "/third.epc";
    from.clear();
    fp = OpenTemporary(target3 + ".tmp", target3 + ".bak", std::string(), &from);
    assert(fp && from.empty() && Exists(fam + "/newer.epc"));
    fclose(fp);

    // The held file is still skipped once nothing else is left.
    remove((fam + "/newer.epc").c_str());
    remove((fam + "/tiny.epc").c_str());
    remove((target + "").c_str());
    remove((target2 + ".tmp").c_str());
    remove((target3 + ".tmp").c_str());
    const std::string target4 = fam + "/fourth.epc";
    from.clear();
    fp = OpenTemporary(target4 + ".tmp", target4 + ".bak", target4, &from);
    assert(fp && from.empty() && Exists(fam + "/held.epc"));
    fclose(fp);
    NoteClosed(fam + "/held.epc");
    assert(!IsHeldOpen(fam + "/held.epc"));
  }

  // A slow card reuses old caches, but keeps the one written last while there
  // is room.
  {
    std::vector<char> alt_storage(pattern.begin(), pattern.end());
    alt_storage.push_back(0);
    assert(mkdtemp(alt_storage.data()));
    const std::string alt = alt_storage.data();
    auto put = [&alt](const std::string &name, time_t mtime) {
      const std::string p = alt + "/" + name;
      FILE *f = fopen(p.c_str(), "wb");
      fwrite("cache", 1, 5, f);
      fclose(f);
      struct timeval tv[2] = {{mtime, 0}, {mtime, 0}};
      utimes(p.c_str(), tv);
    };
    // The cache `name` is opened for writing with recycling asked for, and
    // published; returns the file it took.
    auto write = [&alt, &put](const std::string &name, time_t mtime) {
      const std::string target = alt + "/" + name;
      std::string from;
      FILE *fp = OpenTemporary(target + ".tmp", target + ".bak", target, &from);
      assert(fp);
      fwrite("cache", 1, 5, fp);
      assert(Finish(fp, target + ".tmp", 5) &&
             Publish(target, target + ".tmp", target + ".bak"));
      put(name, mtime);
      return from;
    };
    auto has = [&alt](const char *name) { return Exists(alt + "/" + name); };
    const uint64_t gib = 1024ull * 1024 * 1024;
    sd_space_monitor::Get().total_bytes = 64 * gib;
    sd_space_monitor::Get().free_bytes = 32 * gib;

    // Two books in turn keep both caches.
    put("a.epc", 1000);
    assert(write("b.epc", 2000).empty());
    assert(has("a.epc") && has("b.epc"));
    // A third takes the older one, never the one just written.
    assert(write("c.epc", 3000) == "a.epc");
    assert(has("b.epc") && has("c.epc"));
    // Previous generations are still reused, however recent.
    put("c.epc.bak", 4000);
    assert(write("d.epc", 5000) == "c.epc.bak");
    // Two written in the same second: neither can be called the older.
    remove((alt + "/b.epc").c_str());
    remove((alt + "/d.epc").c_str());
    put("e.epc", 3000);
    assert(write("f.epc", 6000).empty());
    assert(has("c.epc") && has("e.epc"));

    // Space really short: the only other cache is reused, as before.
    remove((alt + "/c.epc").c_str());
    remove((alt + "/e.epc").c_str());
    sd_space_monitor::Get().free_bytes = gib;
    assert(write("g.epc", 7000) == "f.epc");
    sd_space_monitor::Get().free_bytes = sd_space_monitor::Get().total_bytes = 0;
    remove((alt + "/g.epc").c_str());
    rmdir(alt.c_str());
  }

  puts("cache file utils: in-place rewrite, trim and failure safety passed");
}
