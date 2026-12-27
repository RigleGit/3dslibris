/*
    3dslibris - epub_page_cache.cpp
    EPUB persistent page cache serialization.
    Extracted from epub.cpp by Rigle.
*/

#include "book/book_parse_deps.h"
#include "formats/epub/epub_page_cache.h"
#include "formats/common/reflow_block_cache.h"
#include "formats/common/cache_memory_utils.h"

#include "book/book.h"
#include "book/page.h"
#include "book/page_buffer_utils.h"
#include "shared/debug_log.h"
#include "formats/common/page_cache_field_limits.h"
#include "formats/common/page_cache_utils.h"
#include "shared/path_constants.h"
#include "shared/open_cancel_poll.h"
#include <3ds.h>
#include <cerrno>
#include <new>
#include <string.h>
#include <sys/stat.h>
#include <vector>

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
// Skip the old indexed v23 as well: both layouts used incorrect font metrics.
static const u16 kEpubPageCacheVersion = 29;

struct EpubPageCacheHeader {
  u32 magic;
  u16 version;
  u16 title_len;
  u32 page_count;
  u32 chapter_count;
  u32 doc_start_count;
  u32 anchor_count;
  u32 image_count;
  u32 link_href_count;
};


static bool IsValidHeader(const EpubPageCacheHeader &hdr) {
  return hdr.magic == kEpubPageCacheMagic &&
         hdr.version == kEpubPageCacheVersion && hdr.page_count > 0 &&
         hdr.page_count <= 50000 && hdr.chapter_count <= 4000 &&
         hdr.title_len <= 1000 && hdr.doc_start_count <= 4000 &&
         hdr.anchor_count <= 8192 && hdr.image_count <= 65535 &&
         hdr.link_href_count <= 65535;
}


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
  enum Stage {
    Header,
    Title,
    Pages,
    Search,
    Chapters,
    Documents,
    Anchors,
    Images,
    Links,
    Done
  };
  Book *book;
  reflow_block_cache::Reader *block_reader;
  FILE *fp;
  std::string path;
  unsigned char *buffer;
  size_t capacity, begin, end, bytes, calls, file_size;
  bool need_fill, eof;
  Stage stage;
  u32 index;
  Result result;
  EpubPageCacheHeader header;
  u64 started, marks[9];
  State()
      : book(NULL), block_reader(NULL), fp(NULL), buffer(NULL), capacity(65536),
        begin(0), end(0), bytes(0), calls(0), file_size(0), need_fill(true),
        eof(false), stage(Header), index(0), result(Missing), started(0) {
    memset(&header, 0, sizeof(header));
    memset(marks, 0, sizeof(marks));
  }
  ~State() {
    if (fp)
      fclose(fp);
    delete block_reader;
    delete[] buffer;
  }
  void Advance() {
    marks[(unsigned)stage] = osGetTime();
    stage = (Stage)(stage + 1);
    index = 0;
  }
  bool One(page_cache_utils::BufReader &r) {
    using namespace page_cache_utils;
    if (stage == Header) {
      EpubPageCacheHeader h;
      if (!r.ReadRaw(&h, sizeof(h)))
        return false;
      if (!IsValidHeader(h)) {
        result = Corrupt;
        return false;
      }
      header = h;
      book->ReservePageCapacity(h.page_count);
      Advance();
      return true;
    }
    if (stage == Title) {
      std::string title;
      if (!ReadRawString(&r, header.title_len, &title))
        return false;
      if (!title.empty() && !book->TryLoadMetadataFromCache())
        book->SetTitle(title.c_str());
      Advance();
      return true;
    }
    const u32 counts[] = {0,
                          0,
                          header.page_count,
                          header.page_count,
                          header.chapter_count,
                          header.doc_start_count,
                          header.anchor_count,
                          header.image_count,
                          header.link_href_count};
    if (index >= counts[(unsigned)stage]) {
      Advance();
      return true;
    }
    if (stage == Pages || stage == Search) {
      u16 n = 0;
      if (!r.ReadRaw(&n, 2))
        return false;
      const unsigned limit = stage == Pages
                                 ? page_cache_limits::kPageMaxBytes
                                 : book->GetPage(index)->GetLength() + 1;
      if (n > limit) {
        result = Corrupt;
        return false;
      }
      if (!r.Remaining((size_t)n * 4))
        return false;
      std::vector<u32> words(n);
      if (n)
        r.ReadRaw(words.data(), (size_t)n * 4);
      if (stage == Pages) {
        Page *page = book->AppendPage();
        page_buffer_utils::OwnedPageBuffer owned =
            page_buffer_utils::AdoptPageBuffer(&words);
        page->AdoptBuffer(&owned);
      } else {
        Page *page = book->GetPage(index);
        if (!page_search::Valid(words, page->GetLength())) {
          result = Corrupt;
          return false;
        }
        page->SetSearchEvents(words);
      }
    } else {
      u16 page = 0;
      u8 level = 0;
      const bool ref =
          stage == Chapters || stage == Documents || stage == Anchors;
      if (ref && !r.ReadRaw(&page, 2))
        return false;
      if (stage == Chapters && !r.ReadRaw(&level, 1))
        return false;
      u16 n = 0;
      if (!r.ReadRaw(&n, 2))
        return false;
      const unsigned maximum =
          stage == Chapters ? page_cache_limits::kChapterTitleMaxBytes : 2048;
      if (n > maximum || ((stage == Images || stage == Links) && !n) ||
          (ref && stage != Chapters && page >= header.page_count)) {
        result = Corrupt;
        return false;
      }
      if (!r.Remaining(n))
        return false;
      std::string text((const char *)r.cur, n);
      r.cur += n;
      if (stage == Chapters) {
        if (page < header.page_count)
          book->AddChapter(page, text, level);
      } else if (stage == Documents)
        book->SetChapterDocStartPage(text, page);
      else if (stage == Anchors)
        book->SetChapterAnchorPage(text, page);
      else if (stage == Images)
        book->RegisterInlineImage(text);
      else if (!book->RegisterInlineLinkHref(text)) {
        result = Corrupt;
        return false;
      }
    }
    ++index;
    return true;
  }
  void Log() {
#ifdef DSLIBRIS_DEBUG
    DBG_LOGF(
        book->GetStatusReporter(),
        "EPUB cache load: hdr=%llums pages=%llums(%u) chapters=%llums(%u) "
        "doc_starts=%llums(%u) anchors=%llums(%u) images=%llums(%u) "
        "hrefs=%llums(%u) total=%llums",
        (unsigned long long)(marks[Title] - started),
        (unsigned long long)(marks[Search] - marks[Title]), header.page_count,
        (unsigned long long)(marks[Chapters] - marks[Search]),
        header.chapter_count,
        (unsigned long long)(marks[Documents] - marks[Chapters]),
        header.doc_start_count,
        (unsigned long long)(marks[Anchors] - marks[Documents]),
        header.anchor_count,
        (unsigned long long)(marks[Images] - marks[Anchors]),
        header.image_count, (unsigned long long)(marks[Links] - marks[Images]),
        header.link_href_count, (unsigned long long)(osGetTime() - started));
    DBG_LOGF(book->GetStatusReporter(),
             "CACHE IO load bytes=%u calls=%u buffer=%u ms=%llu",
             (unsigned)bytes, (unsigned)calls, (unsigned)capacity,
             (unsigned long long)(osGetTime() - started));
#endif
  }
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
  s.path = path;
  s.started = osGetTime();
  if (!book || book->GetPageCount())
    return s.result = IoError;
  s.fp = fopen(path.c_str(), "rb");
  if (!s.fp)
    return s.result = errno == ENOENT ? Missing : IoError;
  setvbuf(s.fp, NULL, _IONBF, 0);
  struct stat st;
  if (fstat(fileno(s.fp), &st) == 0)
    s.file_size = (size_t)st.st_size;
  uint32_t magic = 0;
  uint16_t version = 0;
  if (fread(&magic, 1, 4, s.fp) == 4 && fread(&version, 1, 2, s.fp) == 2 &&
      magic == kEpubPageCacheMagic &&
      version == reflow_block_cache::Version(reflow_block_cache::Epub)) {
    fclose(s.fp);
    s.fp = NULL;
    s.block_reader = new (std::nothrow) reflow_block_cache::Reader;
    if (!s.block_reader)
      return s.result = NoMemory;
    const reflow_block_cache::Result r = s.block_reader->Begin(book, path, 0);
    return s.result = r == reflow_block_cache::Pending    ? Pending
                      : r == reflow_block_cache::NoMemory ? NoMemory
                                                        : IoError;
  }
  rewind(s.fp);
  s.buffer = new (std::nothrow) unsigned char[s.capacity + 16390];
  if (!s.buffer) {
    s.capacity = 16384;
    s.buffer = new (std::nothrow) unsigned char[s.capacity + 16390];
  }
  if (!s.buffer)
    return s.result = NoMemory;
  return s.result = Pending;
}
LoadSession::Result LoadSession::GetResult() const {
  return state_ ? state_->result : NoMemory;
}
unsigned LoadSession::Progress() const {
  return state_
             ? (state_->block_reader
                    ? (unsigned)state_->block_reader->BytesRead()
                    : (unsigned)(state_->bytes - state_->end + state_->begin))
             : 0;
}
unsigned LoadSession::Total() const {
  return state_ ? (unsigned)state_->file_size : 0;
}

void LoadSession::Cancel() {
  if (state_ && state_->result == Pending) {
    state_->result = Cancelled;
    if (state_->fp) {
      fclose(state_->fp);
      state_->fp = NULL;
    }
    if (state_->block_reader)
      state_->block_reader->Close();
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
  if (s.block_reader) {
    const reflow_block_cache::Result result = s.block_reader->Step();
    if (result == reflow_block_cache::Pending)
      return Pending;
    s.result = result == reflow_block_cache::Complete   ? Complete
               : result == reflow_block_cache::Corrupt  ? Corrupt
               : result == reflow_block_cache::NoMemory ? NoMemory
                                                      : IoError;
    if (s.result != Complete) {
      const unsigned session = s.book->GetOpenSessionId();
      s.book->Close();
      s.book->SetOpenSessionId(session);
    }
    return s.result;
  }
  const u64 start = osGetTime();
  // Do not refill after a CPU yield: prefetched records still own the buffer.
  if (s.need_fill) {
    if (!cache_memory::HasHeadroom(s.capacity * 4, 512 * 1024))
      s.result = NoMemory;
    if (s.begin) {
      memmove(s.buffer, s.buffer + s.begin, s.end - s.begin);
      s.end -= s.begin;
      s.begin = 0;
    }
    if (s.end > 16390)
      s.result = Corrupt;
    else if (s.result == Pending) {
      const size_t got = fread(s.buffer + s.end, 1, s.capacity, s.fp);
      ++s.calls;
      s.bytes += got;
      s.end += got;
      s.eof = !got;
      s.need_fill = false;
      if (ferror(s.fp))
        s.result = IoError;
    }
  }
  while (s.result == Pending && s.stage != State::Done) {
    page_cache_utils::BufReader r(s.buffer + s.begin, s.end - s.begin);
    if (!s.One(r)) {
      s.need_fill = true;
      if (s.eof && s.result == Pending)
        s.result = Corrupt;
      break;
    }
    s.begin = (size_t)(r.cur - s.buffer);
    if (osGetTime() - start >= 50)
      break;
  }
  if (s.stage == State::Done) {
    s.result = Complete;
    s.Log();
  }
  if (s.result != Pending) {
    fclose(s.fp);
    s.fp = NULL;
    if (s.result != Complete) {
      const unsigned session = s.book->GetOpenSessionId();
      s.book->Close();
      s.book->SetOpenSessionId(session);
    }
  }
  return s.result;
}

#ifdef DSLIBRIS_HOST_TEST
void SetCacheDirForTest(const char *dir) {
  g_host_test_cache_dir = dir ? dir : "";
}
#endif

} // namespace epub_page_cache
