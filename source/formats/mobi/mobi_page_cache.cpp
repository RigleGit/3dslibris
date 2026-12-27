#include "book/book_parse_deps.h"
#include "formats/mobi/mobi_page_cache.h"

#include "book/book.h"
#include "formats/common/page_cache_utils.h"
#include "formats/mobi/mobi_kf8.h"
#include "shared/path_constants.h"

#include <string>

namespace mobi_page_cache {
namespace {

#ifdef DSLIBRIS_HOST_TEST
static std::string g_host_test_cache_dir;
#endif

static const std::string &GetEffectiveCacheDir() {
#ifdef DSLIBRIS_HOST_TEST
  if (!g_host_test_cache_dir.empty())
    return g_host_test_cache_dir;
#endif
  return paths::GetMobiCacheDir();
}

// KF8-only books are translated into the MOBI markup (mobi_kf8), so their
// pages are keyed apart from the MOBI7 output of the same layout. The suffix
// is appended only for KF8 sources: every existing MOBI cache keeps its key.
// Bump the number when the translation changes the produced text.
static const char *Kf8VariantSuffix(const char *source) {
  return mobi_kf8::IsKf8File(source) ? ":kf8-1" : "";
}

} // namespace

std::string CachePath(Book *book, const char *source,
                      const page_cache_utils::PageCacheLayoutParams &params) {
  page_cache_utils::PageCacheLayoutParams keyed = params;
  keyed.variant_token = book && book->GetMobiLineWrapFix() ? "1" : "0";
  keyed.variant_token += TextCacheVariant(book);
  keyed.variant_token += Kf8VariantSuffix(source);
  keyed.variant_token +=
      CapturePageCacheFontIdentity(book ? book->GetText() : NULL);
  return page_cache_utils::BuildPageCachePath(GetEffectiveCacheDir(), ".mpc",
                                              source, keyed);
}

#ifdef DSLIBRIS_HOST_TEST
void SetCacheDirForTest(const char *dir) {
  g_host_test_cache_dir = dir ? dir : "";
}
#endif

} // namespace mobi_page_cache
