/*
    3dslibris - epub_page_cache.cpp
    EPUB persistent page cache serialization.
    Extracted from epub.cpp by Rigle.
*/

#include "book/book_parse_deps.h"
#include "formats/epub/epub_page_cache.h"
#include "formats/common/reflow_block_cache.h"

#include "book/book.h"
#include "formats/common/page_cache_utils.h"
#include "shared/path_constants.h"
#include "shared/open_cancel_poll.h"
#include <3ds.h>
#include <cerrno>
#include <new>
#include <sys/stat.h>

namespace {

static const std::string &kEpubCacheDir = paths::GetEpubCacheDir();

#ifdef DSLIBRIS_HOST_TEST
static std::string g_host_test_cache_dir;
#endif

static const std::string &GetEffectiveCacheDir() {
#ifdef DSLIBRIS_HOST_TEST
  if (!g_host_test_cache_dir.empty())
    return g_host_test_cache_dir;
#endif
  return kEpubCacheDir;
}
static const u32 kEpubPageCacheMagic = 0x45504347U;

static std::string BuildCachePath(Book *book, const char *book_path,
                                  const page_cache_utils::PageCacheLayoutParams &params) {
  if (!book_path)
    return std::string();
  page_cache_utils::PageCacheLayoutParams layout_params = params;
  layout_params.variant_token =
      "pub4:" + PublisherCacheVariant(book) + TextCacheVariant(book);
  layout_params.variant_token += CapturePageCacheFontIdentity(book ? book->GetText() : NULL);
  return page_cache_utils::BuildPageCachePath(
      GetEffectiveCacheDir(), ".epc", book_path, layout_params);
}

} // namespace

namespace epub_page_cache {

std::string CachePath(Book *book, const char *source,
                      const page_cache_utils::PageCacheLayoutParams &params) {
  return BuildCachePath(book, source, params);
}

struct LoadSession::State {
  Book *book;
  reflow_block_cache::Reader reader;
  Result result;
  size_t file_size;
  // False for a file that is not of the current layout.
  bool current;
  State()
      : book(NULL), result(Missing), file_size(0), current(false) {}
};
LoadSession::LoadSession() : state_(NULL) {}
LoadSession::~LoadSession() {
  Cancel();
  delete state_;
}
LoadSession::Result LoadSession::Begin(Book *book, const std::string &path) {
  Cancel();
  delete state_;
  state_ = new (std::nothrow) State;
  if (!state_)
    return NoMemory;
  State &s = *state_;
  s.book = book;
  if (!book || book->GetPageCount())
    return s.result = IoError;
  FILE *fp = fopen(path.c_str(), "rb");
  if (!fp)
    return s.result = errno == ENOENT ? Missing : IoError;
  struct stat st;
  if (fstat(fileno(fp), &st) == 0)
    s.file_size = (size_t)st.st_size;
  uint32_t magic = 0;
  uint16_t version = 0;
  s.current = fread(&magic, 1, 4, fp) == 4 && fread(&version, 1, 2, fp) == 2 &&
              magic == kEpubPageCacheMagic &&
              version == reflow_block_cache::Version(reflow_block_cache::Epub);
  fclose(fp);
  if (s.current) {
    const reflow_block_cache::Result r = s.reader.Begin(book, path, 0);
    if (r != reflow_block_cache::Pending)
      return s.result = r == reflow_block_cache::NoMemory ? NoMemory : IoError;
  }
  return s.result = Pending;
}
LoadSession::Result LoadSession::GetResult() const {
  return state_ ? state_->result : NoMemory;
}
unsigned LoadSession::Progress() const {
  return state_ ? (unsigned)state_->reader.BytesRead() : 0;
}
unsigned LoadSession::Total() const {
  return state_ ? (unsigned)state_->file_size : 0;
}

void LoadSession::Cancel() {
  if (state_ && state_->result == Pending) {
    state_->result = Cancelled;
    state_->reader.Close();
    if (state_->book)
      state_->book->Close();
  }
}
LoadSession::Result LoadSession::Step() {
  if (!state_ || state_->result != Pending)
    return GetResult();
  State &s = *state_;
  if (open_cancel_poll::Poll(s.book, s.book->GetStatusReporter(),
                             "epub-cache-load")) {
    Cancel();
    return Cancelled;
  }
  if (s.current) {
    const reflow_block_cache::Result result = s.reader.Step();
    if (result == reflow_block_cache::Pending)
      return Pending;
    s.result = result == reflow_block_cache::Complete   ? Complete
               : result == reflow_block_cache::Corrupt  ? Corrupt
               : result == reflow_block_cache::NoMemory ? NoMemory
                                                        : IoError;
  } else {
    s.result = Corrupt;
  }
  if (s.result != Complete) {
    const unsigned session = s.book->GetOpenSessionId();
    s.book->Close();
    s.book->SetOpenSessionId(session);
  }
  return s.result;
}

#ifdef DSLIBRIS_HOST_TEST
void SetCacheDirForTest(const char *dir) {
  g_host_test_cache_dir = dir ? dir : "";
}
#endif

} // namespace epub_page_cache
