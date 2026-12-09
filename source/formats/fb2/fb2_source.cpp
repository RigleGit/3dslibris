#include "formats/fb2/fb2_source.h"

#include <string.h>
#include <sys/stat.h>

#include "shared/string_utils.h"
#include "shared/zip_buffered_open.h"

namespace fb2_source {

Reader::Reader()
    : fp_(NULL), is_zip_(false), zip_(NULL), size_(0), consumed_(0),
      zip_done_(false) {}

Reader::~Reader() { Close(); }

void Reader::Close() {
  if (fp_) {
    fclose(fp_);
    fp_ = NULL;
  }
  if (zip_) {
    unzCloseCurrentFile(zip_);
    unzClose(zip_);
    zip_ = NULL;
  }
  is_zip_ = false;
  size_ = 0;
  consumed_ = 0;
  zip_done_ = false;
}

bool Reader::Open(const char *path) {
  Close();
  if (!path)
    return false;
  FILE *fp = fopen(path, "rb");
  if (!fp)
    return false;
  unsigned char magic[4] = {0, 0, 0, 0};
  const size_t got = fread(magic, 1, sizeof(magic), fp);
  const bool zip = got == sizeof(magic) && magic[0] == 'P' && magic[1] == 'K' &&
                   magic[2] == 3 && magic[3] == 4;
  if (zip) {
    fclose(fp);
    return OpenZipEntry(path);
  }
  struct stat st;
  if (fseek(fp, 0, SEEK_SET) != 0 || fstat(fileno(fp), &st) != 0 ||
      st.st_size < 0) {
    fclose(fp);
    return false;
  }
  fp_ = fp;
  size_ = (uint64_t)st.st_size;
  return true;
}

bool Reader::OpenZipEntry(const char *path) {
  unzFile uf = zip_buffered_open::Open(path);
  if (!uf)
    return false;
  char name[512];
  unz_file_info info;
  for (int rc = unzGoToFirstFile(uf); rc == UNZ_OK; rc = unzGoToNextFile(uf)) {
    if (unzGetCurrentFileInfo(uf, &info, name, sizeof(name), NULL, 0, NULL,
                              0) != UNZ_OK)
      break;
    if (!HasExtCI(name, ".fb2"))
      continue;
    if (unzOpenCurrentFile(uf) != UNZ_OK)
      break;
    zip_ = uf;
    is_zip_ = true;
    size_ = info.uncompressed_size;
    return true;
  }
  unzClose(uf);
  return false;
}

long Reader::Read(void *buf, size_t n) {
  if (!buf)
    return -1;
  if (fp_) {
    const size_t got = fread(buf, 1, n, fp_);
    if (got < n && ferror(fp_))
      return -1;
    consumed_ += got;
    return (long)got;
  }
  if (zip_done_)
    return 0;
  if (!zip_)
    return -1;
  size_t total = 0;
  char *out = static_cast<char *>(buf);
  while (total < n) {
    const size_t want = n - total;
    const int got = unzReadCurrentFile(
        zip_, out + total, (unsigned)(want > 0x40000000u ? 0x40000000u : want));
    if (got < 0)
      return -1;
    if (got == 0)
      break;
    total += (size_t)got;
  }
  consumed_ += total;
  if (consumed_ > size_)
    return -1;
  if (total < n || consumed_ == size_) {
    // End of entry (or every byte the header announced was delivered): the
    // count must match the header and the CRC must check out, or the archive
    // is truncated or corrupt. Callers that read exactly Size() bytes never
    // ask past the end, so the check cannot wait for a short read.
    const bool intact =
        consumed_ == size_ && unzCloseCurrentFile(zip_) == UNZ_OK;
    unzClose(zip_);
    zip_ = NULL;
    if (!intact)
      return -1;
    zip_done_ = true;
  }
  return (long)total;
}

long ReadCallback(void *ctx, void *buf, size_t n) {
  return ctx ? static_cast<Reader *>(ctx)->Read(buf, n) : -1;
}

} // namespace fb2_source
