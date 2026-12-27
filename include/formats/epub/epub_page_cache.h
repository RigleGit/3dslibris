/*
    3dslibris - epub_page_cache.h
    EPUB persistent page cache serialization.
    Extracted from epub.cpp by Rigle.
*/

#pragma once

#include <3ds.h>
#include <stdio.h>
#include <string>

class Book;

namespace page_cache_utils {
struct PageCacheLayoutParams;
}
namespace epub_page_cache {
std::string CachePath(Book *book, const char *source,
                      const page_cache_utils::PageCacheLayoutParams &params);
class LoadSession {
public:
  enum Result {
    Pending,
    Complete,
    Missing,
    Cancelled,
    Corrupt,
    IoError,
    NoMemory
  };
  LoadSession();
  ~LoadSession();
  Result Begin(Book *book, const std::string &path);
  Result Step();
  void Cancel();
  Result GetResult() const;
  unsigned Progress() const;
  unsigned Total() const;

private:
  struct State;
  State *state_;
  LoadSession(const LoadSession &);
  LoadSession &operator=(const LoadSession &);
};

#ifdef DSLIBRIS_HOST_TEST
void SetCacheDirForTest(const char *dir);
#endif

} // namespace epub_page_cache
