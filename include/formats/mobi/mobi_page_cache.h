#pragma once

#include <3ds.h>
#include <string>
#include "formats/common/page_cache_utils.h"

class Book;

namespace mobi_page_cache {
std::string CachePath(Book *book,const char *source,const page_cache_utils::PageCacheLayoutParams &params);
#ifdef DSLIBRIS_HOST_TEST
void SetCacheDirForTest(const char *dir);
#endif

} // namespace mobi_page_cache
