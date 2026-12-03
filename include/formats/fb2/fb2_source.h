#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "minizip/unzip.h"

namespace fb2_source {

// Sequential reader over one FictionBook document. The source is either a
// plain .fb2 file or the first *.fb2 entry of a ZIP archive (.fbz, .fb2.zip).
// The container is chosen by content (ZIP local header magic), not by name,
// so a misnamed file still opens as what it really is.
class Reader {
public:
  Reader();
  ~Reader();

  bool Open(const char *path);
  void Close();

  bool IsZip() const { return is_zip_; }
  // Uncompressed size of the FB2 document in bytes.
  uint64_t Size() const { return size_; }
  // Fills buf with up to n bytes and returns how many were read: fewer than n
  // only at the end of the document. Returns -1 on a read or CRC error, or if
  // the ZIP entry holds a different number of bytes than its header claims.
  long Read(void *buf, size_t n);

private:
  bool OpenZipEntry(const char *path);

  FILE *fp_;
  bool is_zip_;
  unzFile zip_;
  uint64_t size_;
  uint64_t consumed_;
  bool zip_done_;

  Reader(const Reader &);
  Reader &operator=(const Reader &);
};

// xml_parse_utils::XmlReadFn adapter: ctx is a Reader*.
long ReadCallback(void *ctx, void *buf, size_t n);

} // namespace fb2_source
