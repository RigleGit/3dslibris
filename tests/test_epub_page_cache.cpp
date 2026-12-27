#include "ui/text.h"
#include "formats/common/page_cache_utils.h"
#include "book/book.h"
#include "book/book_context.h"
#include "book/page.h"
#include "formats/epub/epub_page_cache.h"
#include "formats/common/reflow_block_cache.h"
#include "file_write_failure_utils.h"
#include "legacy_page_cache_writers.h"
#include "shared/status_reporter.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <new>

static bool refuse_large_array=false, refuse_all_arrays=false;
static unsigned refused_arrays=0;
void *operator new[](size_t n,const std::nothrow_t &) noexcept {
  if(refuse_all_arrays || (refuse_large_array && n==65536)){++refused_arrays;return NULL;}
  return ::operator new[](n);
}
#undef write
extern "C" ssize_t write(int,const void *,size_t);
static bool observe_block_writes=false;
static size_t largest_block_write=0;
extern "C" ssize_t ObserveBlockWrite(int fd,const void *p,size_t n) {
  if(observe_block_writes) largest_block_write=std::max(largest_block_write,n);
  return write(fd,p,n);
}

#undef read
extern "C" ssize_t read(int, void *, size_t);
static bool count_block_reads = false;
static unsigned block_reads = 0;
extern "C" ssize_t ObserveBlockRead(int fd, void *data, size_t size) {
  if (count_block_reads)
    ++block_reads;
  return read(fd, data, size);
}

#include <zlib.h>
#undef uncompress
extern "C" int uncompress(Bytef *, uLongf *, const Bytef *, uLong);
static bool fail_inflate_memory = false;
static unsigned forced_inflate_calls = 0;
static unsigned inflate_failure_limit = ~0u;
extern "C" int ObserveUncompress(Bytef *out, uLongf *size, const Bytef *in,
                                 uLong n) {
  if (fail_inflate_memory && forced_inflate_calls < inflate_failure_limit) {
    ++forced_inflate_calls;
    return Z_MEM_ERROR;
  }
  return uncompress(out, size, in, n);
}

#ifdef DSLIBRIS_TEST_CLOCK
long long dslibris_test_clock = 0;
long long dslibris_test_clock_step = 1;
#endif

namespace mobi_page_cache {
void SavePending(Book *) {}
}

namespace {

int failures = 0;
const char *const kBookPath = "/tmp/3dslibris-epub-cache-owner.epub";

void Require(bool ok, const char *label) {
  if (!ok) {
    fprintf(stderr, "fixture failed: %s\n", label);
    std::exit(1);
  }
}

void Check(bool ok, const char *label) {
  if (!ok) {
    fprintf(stderr, "FAIL: %s\n", label);
    ++failures;
  }
}

// The file header is part of the persistent format, not a production seam.
struct CacheHeader {
  u32 magic;
  u16 version, title_len;
  u32 pages, chapters, docs, anchors, images, links;
};

struct Fixture {
  BookContext ctx;
  Book source;
  std::string directory;

  Fixture() : source(ctx) {
    char pattern[] = "/tmp/3dslibris-epub-owner-XXXXXX";
    Require(mkdtemp(pattern) != NULL, "temporary cache directory");
    directory = pattern;
    epub_page_cache::SetCacheDirForTest(directory.c_str());
  }

  ~Fixture() {
    source.Close();
    const std::string path = CacheFile();
    if (!path.empty()) remove(path.c_str());
    rmdir(directory.c_str());
    epub_page_cache::SetCacheDirForTest(NULL);
  }

  std::string CacheFile() const {
    DIR *dir = opendir(directory.c_str());
    Require(dir != NULL, "open cache directory");
    std::string path;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
      const std::string name = entry->d_name;
      // .bak/.tmp are spare generations kept for in-place rewrites.
      const bool spare =
          (name.size() > 4 && (name.compare(name.size() - 4, 4, ".bak") == 0 ||
                               name.compare(name.size() - 4, 4, ".tmp") == 0));
      if (name[0] != '.' && !spare) path = directory + "/" + name;
    }
    closedir(dir);
    return path;
  }

  void AddPages(int count, int length = 2) {
    std::vector<u32> text(length, 'a');
    for (int i = 0; i < count; ++i)
      source.AppendPage()->SetBuffer(text.data(), length);
  }

  std::string Path() {
    return epub_page_cache::CachePath(
        &source, kBookPath,
        page_cache_utils::BuildLayoutParams(kBookPath, 14, 2, 0, 0, 0, 12, 12,
                                            10, 36, NULL));
  }

  // The v29 file that older versions wrote for this book.
  void Save() {
    Require(legacy_cache::WriteEpubV29(source, Path()), "v29 cache written");
  }

  epub_page_cache::LoadSession::Result LoadResult(Book *book) {
    epub_page_cache::LoadSession session;
    auto result = session.Begin(book, Path());
    while (result == epub_page_cache::LoadSession::Pending)
      result = session.Step();
    return result;
  }

  bool Load(Book *book) {
    return LoadResult(book) == epub_page_cache::LoadSession::Complete;
  }

  CacheHeader ReadHeader() {
    CacheHeader header;
    FILE *fp = fopen(CacheFile().c_str(), "rb");
    Require(fp != NULL, "open saved cache");
    Require(fread(&header, 1, sizeof(header), fp) == sizeof(header), "read header");
    fclose(fp);
    return header;
  }

  void PatchPageIndex(long offset, u16 value) {
    FILE *fp = fopen(CacheFile().c_str(), "r+b");
    Require(fp != NULL, "open cache for mutation");
    Require(fseek(fp, offset, SEEK_SET) == 0, "seek mutation");
    Require(fwrite(&value, 1, sizeof(value), fp) == sizeof(value), "write mutation");
    fclose(fp);
  }
};

void CheckRejected(Fixture &fixture, const char *label) {
  Book loaded(fixture.ctx);
  loaded.SetOpenSessionId(317);
  // Corrupt is what makes the preparation delete the file and rebuild it.
  Check(fixture.LoadResult(&loaded) == epub_page_cache::LoadSession::Corrupt,
        label);
  Check(loaded.GetOpenSessionId() == 317,
        "failed cache load preserves opening session");
  Check(loaded.GetPageCount() == 0, "rejection clears partially loaded pages");
  Check(loaded.GetChapterDocStartPages().empty() &&
            loaded.GetChapterAnchorPages().empty(),
        "rejection clears partially loaded navigation");
}

bool SaveBlocks(Book &book, const std::string &path) {
  reflow_block_cache::Writer writer;
  if (!writer.Begin(&book, path) ||
      !writer.AppendDocument(0, book.GetPageCount()))
    return false;
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  if (!writer.Finish())
    return false;
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  return writer.GetResult() == reflow_block_cache::Complete;
}

bool LoadBlocks(Book &book, const std::string &path) {
  reflow_block_cache::Reader reader;
  if (reader.Begin(&book, path, 0) != reflow_block_cache::Pending)
    return false;
  while (reader.Step() == reflow_block_cache::Pending) {
  }
  return reader.GetResult() == reflow_block_cache::Complete;
}

void TestPreviousLayoutCacheIsRejected() {
  Fixture fixture;
  fixture.AddPages(1);
  fixture.Save();
  Check(fixture.CacheFile() == fixture.directory + "/df226dcf559087c9.epc",
        "EPUB layout cache identity (includes paragraph composition vB)");
  for (u16 version : {21,22,23}) {
    fixture.Save();
    fixture.PatchPageIndex(sizeof(u32), version);
    CheckRejected(fixture, "layouts measured before the font fix are rebuilt");
  }
}

void TestBufferedWriteFailureRemovesCache() {
  Fixture fixture;
  fixture.AddPages(2);
  const std::string path = fixture.directory + "/write.epc";
  Require(file_write_failure::Run([&]() { SaveBlocks(fixture.source, path); }),
          "run save with a real file-size limit");
  Check(access(path.c_str(), F_OK) != 0,
        "failed write never publishes an incomplete EPUB cache");
  Check(SaveBlocks(fixture.source, path), "save works after a write failure");
  Book loaded(fixture.ctx);
  Check(LoadBlocks(loaded, path) && loaded.GetPageCount() == 2,
        "EPUB cache can be saved and reopened after a write failure");
  loaded.Close();
}

void TestNavigationIndicesAreValidated() {
  // Both readers own validation separately; exercise the actual size cutoff.
  for (bool large : {false, true}) {
    const int count = large ? 4200 : 1;
    const int length = large ? 1024 : 2;
    for (int anchor = 0; anchor < 2; ++anchor) {
      for (u16 invalid : {u16(count), u16(65535)}) {
        Fixture fixture;
        fixture.AddPages(count, length);
        if (anchor)
          fixture.source.SetChapterAnchorPage("chapter.xhtml#start", 0);
        else
          fixture.source.SetChapterDocStartPage("chapter.xhtml", 0);
        fixture.Save();
        const CacheHeader header = fixture.ReadHeader();
        // Page records, then one empty search-events record for every page.
        const long navigation = sizeof(header) + header.title_len +
            count * (2 * sizeof(u16) + length * sizeof(u32));
        fixture.PatchPageIndex(navigation, invalid);
        CheckRejected(fixture, anchor ? "out-of-range anchor rejects cache"
                                      : "out-of-range document start rejects cache");
      }
    }
  }
}

void TestSaveOmitsUnresolvedNavigation() {
  Fixture fixture;
  fixture.AddPages(2);
  fixture.source.SetChapterDocStartPage("valid.xhtml", 0);
  fixture.source.SetChapterAnchorPage("valid.xhtml#start", 1);
  // Empty trailing spine documents and anchors can point at the next page.
  fixture.source.SetChapterDocStartPage("empty.xhtml", 2);
  fixture.source.SetChapterAnchorPage("empty.xhtml#end", 2);
  fixture.source.SetChapterDocStartPage("bad.xhtml", 65535);
  fixture.source.SetChapterAnchorPage("bad.xhtml#end", 65535);
  const std::string path = fixture.directory + "/maps.epc";
  Require(SaveBlocks(fixture.source, path), "save with unresolved navigation");
  Book loaded(fixture.ctx);
  Check(LoadBlocks(loaded, path), "filtered navigation cache remains reusable");
  u16 page = 99;
  Check(loaded.FindChapterDocStartPage("valid.xhtml", &page) && page == 0,
        "valid document start survives save");
  Check(loaded.FindChapterAnchorPage("valid.xhtml#start", &page) && page == 1,
        "valid anchor survives save");
  Check(!loaded.FindChapterDocStartPage("empty.xhtml", &page) &&
            !loaded.FindChapterAnchorPage("empty.xhtml#end", &page) &&
            !loaded.FindChapterDocStartPage("bad.xhtml", &page) &&
            !loaded.FindChapterAnchorPage("bad.xhtml#end", &page),
        "unresolved navigation is omitted instead of invalidating every reopen");
  loaded.Close();
}

void TestLargeCachePreservesEarlierReadFailure(bool search_record) {
  Fixture fixture;
  fixture.AddPages(4200, 1024);
  fixture.Save();
  struct stat st;
  Require(stat(fixture.CacheFile().c_str(), &st) == 0 &&
              st.st_size > 16 * 1024 * 1024,
          "fixture reaches production streaming cutoff");
  const CacheHeader header = fixture.ReadHeader();
  const long pages_begin = sizeof(header) + header.title_len;
  const long offset = search_record
      ? pages_begin + 4200L * (sizeof(u16) + 1024 * sizeof(u32))
      : pages_begin;
  fixture.PatchPageIndex(offset, 65535);
  CheckRejected(fixture, search_record ? "stream search failure cannot be reset by chapters"
                                       : "stream page failure cannot be reset by chapters");
}

void TestBlockWriterCountsMatchSerializedPages() {
  Fixture fixture;
  fixture.AddPages(1);
  const std::string path = fixture.directory + "/counts.epc";
  reflow_block_cache::Writer writer;
  Require(writer.Begin(&fixture.source, path) && writer.AppendDocument(0, 1),
          "write first page");
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  Check(!writer.AppendDocument(0, 1), "duplicate batch is rejected");
  fixture.AddPages(1);
  Check(!writer.Finish(), "unwritten page rejects finalization");
  writer.Abort();
  Check(access(path.c_str(), F_OK) != 0 &&
            access((path + ".tmp").c_str(), F_OK) != 0,
        "incomplete writer leaves no partial cache");
}

static unsigned ResidentSweepReads(Fixture &fixture, const std::string &path,
                                   bool backward) {
  Book book(fixture.ctx);
  book.SetPosition(backward ? 79 : 0);
  reflow_block_cache::Reader reader;
  Require(reader.Begin(&book, path, 128 * 1024) == reflow_block_cache::Pending,
          "begin sweep reader");
  while (reader.Step() == reflow_block_cache::Pending) {
  }
  block_reads = 0;
  count_block_reads = true;
  for (unsigned i = 0; i < 80; ++i) {
    const unsigned page = backward ? 79 - i : i;
    reader.Request(page);
    reader.Pin(page);
    unsigned turns = 0;
    while (reader.Step() == reflow_block_cache::Pending && ++turns < 40) {
    }
    reader.FrameEnd();
    Check(reader.IsReady(page), "sweep reaches every page");
  }
  count_block_reads = false;
  return block_reads;
}

void TestBlockCacheRoundtrip() {
  Fixture fixture;
  fixture.AddPages(80, 1024);
  fixture.source.SetTitle("Block cache");
  fixture.source.AddChapter(31, "Middle", 1);
  fixture.source.SetChapterDocStartPage("one.xhtml", 0);
  fixture.source.SetChapterDocStartPage("two.xhtml", 40);
  fixture.source.SetChapterAnchorPage("two.xhtml#anchor", 47);
  fixture.source.RegisterInlineLinkHref("two.xhtml#anchor");
  std::vector<u32> linked;
  for (unsigned i = 0; i < 256; ++i) {
    linked.push_back(TEXT_LINK_START);
    linked.push_back(1);
    linked.push_back('x');
    linked.push_back(TEXT_LINK_END);
  }
  fixture.source.GetPage(47)->SetBuffer(linked.data(), linked.size());
  page_search::Events events;
  page_search::Annotate(events, 2, page_search::Space);
  fixture.source.GetPage(47)->SetSearchEvents(events);
  const std::string path = fixture.directory + "/blocks.epc";
  reflow_block_cache::Writer writer;
  Require(writer.Begin(&fixture.source, path), "begin block writer");
  Require(writer.AppendDocument(0, 40), "first document");
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  Require(writer.AppendDocument(40, 80), "second document");
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  Require(writer.Finish(), "start publishing index");
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  Check(writer.GetResult() == reflow_block_cache::Complete,
        "publish complete v23 cache");
  // A replacement must never damage the already published cache.
  Require(writer.Begin(&fixture.source, path), "begin replacement to cancel");
  Require(writer.AppendDocument(0, 40), "append cancelled replacement");
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  writer.Abort();
  Check(access((path + ".tmp").c_str(), F_OK) != 0,
        "v23 cancellation removes only temporary output");
  const std::string blocked_backup = path + ".bak";
  Require(mkdir(blocked_backup.c_str(), 0700) == 0, "block backup publication");
  FILE *blocker = fopen((blocked_backup + "/keep").c_str(), "wb");
  Require(blocker != NULL, "create deterministic publication refusal");
  fclose(blocker);
  Require(writer.Begin(&fixture.source, path), "begin failing replacement");
  Require(writer.AppendDocument(0, 80), "append failing replacement");
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  Require(writer.Finish(), "finalize failing replacement");
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  Check(writer.GetResult() == reflow_block_cache::IoError,
        "v23 publication failure is explicit");
  writer.Abort();
  Check(access((path + ".tmp").c_str(), F_OK) != 0,
        "failed replacement cleans temporary output");
  remove((blocked_backup + "/keep").c_str());
  rmdir(blocked_backup.c_str());
  // The following independent read checks that the previous content survived.
  struct stat info;
  stat(path.c_str(), &info);
  Book memory_limited(fixture.ctx);
  reflow_block_cache::Reader failed_reader;
  Require(failed_reader.Begin(&memory_limited, path, 0) ==
              reflow_block_cache::Pending,
          "start failing inflater");
  fail_inflate_memory = true;
  forced_inflate_calls = 0;
  while (failed_reader.Step() == reflow_block_cache::Pending) {
  }
  fail_inflate_memory = false;
  Check(forced_inflate_calls > 0 &&
            failed_reader.GetResult() == reflow_block_cache::NoMemory,
        "inflate allocation failure is not cache corruption");
  Check(access(path.c_str(), R_OK) == 0, "inflate OOM keeps the cache");
  failed_reader.Close();
  memory_limited.Close();
  Book loaded(fixture.ctx);
  reflow_block_cache::Reader reader;
  Require(reader.Begin(&loaded, path, 0) == reflow_block_cache::Pending,
          "open complete block reader");
  block_reads = 0;
  count_block_reads = true;
  unsigned steps = 0;
  while (reader.Step() == reflow_block_cache::Pending)
    ++steps;
  count_block_reads = false;
  Check(block_reads <= 4,
        "complete reader groups adjacent small blocks into bounded reads");
  Check(reader.GetResult() == reflow_block_cache::Complete && steps > 1,
        "v23 loading is cooperative");
  Check(steps < 40, "complete reader batches decoded pages rather than waiting "
                    "one frame per page");
  Check(loaded.GetPageCount() == 80 && loaded.GetPage(79)->GetLength() == 1024,
        "all pages restored");
  Check(loaded.GetPage(47)->GetSearchEvents() == events,
        "search events restored");
  Check(loaded.GetChapters().size() == 1 && loaded.GetChapters()[0].page == 31,
        "chapters restored");
  u16 target = 0;
  Check(loaded.FindChapterAnchorPage("two.xhtml#anchor", &target) &&
            target == 47,
        "anchors restored");
  stat(path.c_str(), &info);
  Check(info.st_size < 80 * 1024, "block format reduces repetitive content");
  reader.Close();
  loaded.Close();
  loaded.SetPosition(47);
  reader.Begin(&loaded, path, 128 * 1024);
  unsigned initial_steps = 0;
  while (reader.Step() == reflow_block_cache::Pending && ++initial_steps < 200) {
  }
  Check(reader.GetResult() == reflow_block_cache::Complete &&
            reader.IsReady(47) && !reader.IsReady(0),
        "partial reader starts at saved position");
  Check(info.st_size <= 65536 || reader.BytesRead() < (size_t)info.st_size,
        "partial reopen avoids unrelated blocks");
  const size_t bytes_before_neighbor = reader.BytesRead();
  Require(reader.Request(48), "request decoded neighbor");
  Check(reader.IsReady(48) && reader.BytesRead() == bytes_before_neighbor,
        "decoded neighbors are available immediately without I/O or another "
        "frame");
  reader.Request(47);
  reader.Pin(47);
  const u32 *pinned = loaded.GetPage(47)->GetBuffer();
  Text text;
  std::vector<u16> left(400 * 240), right(400 * 240);
  text.screentop = left.data();
  text.screenbottom = right.data();
  text.screen = right.data();
  text.capture_rendered_text = true;
  loaded.GetPage(47)->Draw(&text);
  const size_t selections =
      loaded.GetPage(47)->GetRenderedSelectables().capacity() *
      sizeof(Page::SelectableRenderEntry);
  reader.FrameEnd();
  Check(selections > 0 && reader.ResidentBytes() >= selections,
        "residency includes rendered selectable storage");
  Check(reader.ResidentBytes() <= 128 * 1024,
        "frame boundary trims auxiliary page payload");
  for (unsigned page = 0; page < 80; ++page) {
    reader.Request(page);
    unsigned turns = 0;
    while (reader.Step() == reflow_block_cache::Pending && ++turns < 40) {
    }
    Check(reader.GetResult() == reflow_block_cache::Complete &&
              reader.IsReady(page),
          "residency makes progress when eviction is needed");
    Check(reader.ResidentBytes() <= 128 * 1024, "payload stays within budget");
    Check(loaded.GetPage(47)->GetBuffer() == pinned,
          "visible page remains pinned");
  }
  fail_inflate_memory = true;
  forced_inflate_calls = 0;
  inflate_failure_limit = 1;
  reader.Request(0);
  unsigned retries = 0;
  while (reader.Step() == reflow_block_cache::Pending && ++retries < 20) {
  }
  fail_inflate_memory = false;
  Check(forced_inflate_calls == 1 &&
            reader.GetResult() == reflow_block_cache::Complete &&
            reader.IsReady(0),
        "resident inflate OOM retries after releasing unrelated payload");
  Check(loaded.GetPage(47)->GetBuffer() == pinned &&
            reader.ResidentBytes() <= 128 * 1024,
        "OOM retry preserves pinned page and residency budget");
  fail_inflate_memory = true;
  forced_inflate_calls = 0;
  inflate_failure_limit = ~0u;
  reader.Request(79);
  retries = 0;
  while (reader.Step() == reflow_block_cache::Pending && ++retries < 20) {
  }
  fail_inflate_memory = false;
  Check(reader.GetResult() == reflow_block_cache::NoMemory &&
            forced_inflate_calls == 2 && retries < 20,
        "persistent resident OOM retries once and stops");
  Check(loaded.GetPage(47)->GetBuffer() == pinned &&
            access(path.c_str(), R_OK) == 0,
        "persistent OOM keeps visible page and cache");
  reader.Close();
  loaded.Close();
  const unsigned forward_reads = ResidentSweepReads(fixture, path, false);
  const unsigned backward_reads = ResidentSweepReads(fixture, path, true);
  // The fixture has five blocks. A forward window per block needed five reads
  // when paging backward; ending the window at the requested block lets
  // earlier neighbors share it. Text and search blocks still alternate in the
  // single 64 KiB window, so three reads is the bound for this layout.
  Check(forward_reads == 0 && backward_reads <= 3,
        "backward paging shares physical reads between neighboring blocks");
  loaded.SetPosition(47);
  Require(loaded.StartReflowPageCache(path, 128 * 1024),
          "attach private page backend");
  while (loaded.AdvanceReflowPageCache() > 0) {
  }
  Check(loaded.IsReflowPageReady(47), "Book restores saved page");
  loaded.SetPosition(79);
  Check(loaded.GetPosition() == 47,
        "navigation waits before committing position");
  while (loaded.AdvanceReflowPageCache() > 0) {
  }
  Check(loaded.GetPosition() == 79 && loaded.IsReflowPageReady(79),
        "loaded navigation commits target");
  loaded.SetPosition(78);
  Check(loaded.GetPosition() == 78 && !loaded.HasPendingReflowNavigation() &&
            loaded.IsReflowPageReady(78),
        "cached neighbor navigation commits synchronously");
  loaded.Close();
  loaded.SetPosition(150);
  Require(loaded.StartReflowPageCache(path, 128 * 1024),
          "open cache with stale saved position");
  while (loaded.AdvanceReflowPageCache() > 0) {}
  Check(loaded.GetPosition() == 79 && loaded.IsReflowPageReady(79),
        "cache open clamps stale position to resident last page");
  loaded.SetPosition(0);
  Check(loaded.GetPosition() >= 0 && loaded.GetPosition() < 80,
        "pending navigation never exposes stale out-of-range position");
  while (loaded.AdvanceReflowPageCache() > 0) {}
  Check(loaded.GetPosition() == 0 && loaded.GetPage()->GetLength() > 0,
        "navigation from stale saved position reaches first page");
  loaded.Close();
  loaded.SetPosition(150);
  Require(loaded.StartReflowPageCache(path, 128 * 1024),
          "start stale cache before first page is resident");
  while (!loaded.GetPageCount() && loaded.AdvanceReflowPageCache() > 0) {}
  loaded.SetPosition(0);
  Check(loaded.GetPosition() >= 0 && loaded.GetPosition() < 80,
        "navigation during initial cache load clamps previous position");
  while (loaded.AdvanceReflowPageCache() > 0) {}
  Check(loaded.GetPosition() == 0 && loaded.IsReflowPageReady(0),
        "initial pending navigation commits requested page");
  loaded.Close();
  epub_page_cache::LoadSession facade;
  facade.Begin(&loaded, path);
  while (facade.Step() == epub_page_cache::LoadSession::Pending) {
  }
  Check(facade.GetResult() == epub_page_cache::LoadSession::Complete &&
            loaded.GetPageCount() == 80,
        "v23 reopens through the shared complete reader");
  loaded.Close();
  const u32 *prepared = fixture.source.GetPage(0)->GetBuffer();
  fixture.source.SetOpenSessionId(901);
  reflow_block_cache::Reader *validated = new reflow_block_cache::Reader;
  Require(validated->Begin(&fixture.source, path, 128 * 1024, true) ==
              reflow_block_cache::Pending,
          "validate index while prepared pages remain resident");
  while (validated->Step() == reflow_block_cache::Pending) {
  }
  Check(validated->GetResult() == reflow_block_cache::Complete &&
            fixture.source.GetPage(0)->GetBuffer() == prepared,
        "index validation preserves prepared page buffers");
  const size_t checked_bytes = validated->BytesRead();
  Require(validated->ActivatePreparedPages() &&
              fixture.source.AdoptPreparedReflowPageCache(validated),
          "adopt checked cache without closing the book");
  while (fixture.source.AdvanceReflowPageCache() > 0) {
  }
  Check(fixture.source.GetOpenSessionId() == 901 &&
            fixture.source.GetPage(0)->GetBuffer() == prepared,
        "resident activation preserves session and visible payload");
  Check(validated->BytesRead() == checked_bytes,
        "activation does not reread the saved page from SD");
  FILE *fp = fopen(path.c_str(), "r+b");
  fseek(fp, 35, SEEK_SET);
  int byte = fgetc(fp);
  fseek(fp, 35, SEEK_SET);
  fputc(byte ^ 64, fp);
  fclose(fp);
  reader.Begin(&loaded, path, 0);
  while (reader.Step() == reflow_block_cache::Pending) {
  }
  Check(reader.GetResult() == reflow_block_cache::Corrupt,
        "block CRC detects changed data");
  reader.Close();
  loaded.Close();
  remove(path.c_str());
}

void TestLongBlockIndexStrings() {
  Fixture fixture;
  fixture.AddPages(1);
  const std::string title =
      std::string(999, 'a') + "\xc3\xa9" + std::string(200, 'b');
  const std::string href(4096, 'h');
  fixture.source.SetTitle(title.c_str());
  fixture.source.AddChapter(0, std::string(3000, 'c'));
  fixture.source.RegisterInlineLinkHref(href);
  fixture.source.SetChapterDocStartPage(href, 0);
  const std::string path = fixture.directory + "/long.epc";
  reflow_block_cache::Writer writer;
  Require(writer.Begin(&fixture.source, path) && writer.AppendDocument(0, 1),
          "begin long metadata cache");
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  Check(writer.Finish(), "long metadata can finish cache");
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  Check(writer.GetResult() == reflow_block_cache::Complete,
        "display labels cannot disable caching");
  Book loaded(fixture.ctx);
  reflow_block_cache::Reader reader;
  reader.Begin(&loaded, path, 0);
  while (reader.Step() == reflow_block_cache::Pending) {
  }
  Check(reader.GetResult() == reflow_block_cache::Complete,
        "long metadata reopens");
  if (reader.GetResult() == reflow_block_cache::Complete) {
    Check(std::string(loaded.GetTitle()) == std::string(999, 'a'),
          "display title truncates at a UTF8 boundary");
    Check(loaded.GetChapters()[0].title == std::string(2048, 'c'),
          "chapter display label is bounded");
    const std::string *restored = loaded.GetInlineLinkHref(1);
    u16 page = 99;
    Check(restored && *restored == href &&
              loaded.FindChapterDocStartPage(href, &page) && page == 0,
          "resource identities are never truncated");
  }
  reader.Close();
  loaded.Close();
  writer.Abort();
  remove(path.c_str());
}

void TestCooperativeLegacyLoad() {
  Fixture fixture;
  fixture.AddPages(60, 1024);
  fixture.Save();
  Book loaded(fixture.ctx);
  epub_page_cache::LoadSession reader;
  Check(reader.Begin(&loaded, fixture.CacheFile()) ==
            epub_page_cache::LoadSession::Pending,
        "legacy load opens without decoding all pages");
  Check(loaded.GetPageCount() == 0,
        "begin never exposes partial page collection");
  unsigned steps = 0;
  while (reader.Step() == epub_page_cache::LoadSession::Pending)
    ++steps;
  Check(reader.GetResult() == epub_page_cache::LoadSession::Complete &&
            steps > 1 && loaded.GetPageCount() == 60,
        "bounded buffered load restores complete book");
  loaded.Close();
  reader.Begin(&loaded, fixture.CacheFile());
  reader.Step();
  reader.Cancel();
  Check(reader.GetResult() == epub_page_cache::LoadSession::Cancelled &&
            loaded.GetPageCount() == 0,
        "cancelling clears partial pages");
  Check(access(fixture.CacheFile().c_str(), R_OK) == 0,
        "cancellation preserves valid input file");
}

#if defined(DSLIBRIS_DEBUG) && defined(DSLIBRIS_TEST_CLOCK)
struct MetricsReporter : IStatusReporter {
  std::string load;
  void PrintStatus(const char *message) override {
    if (strstr(message, "EPUB cache load: hdr=")) load = message;
  }
  void PrintStatus(std::string message) override { PrintStatus(message.c_str()); }
};

unsigned long long Metric(const std::string &message, const char *key) {
  const size_t start = message.find(key);
  Check(start != std::string::npos, key);
  return start == std::string::npos ? 0 :
      strtoull(message.c_str() + start + strlen(key), NULL, 10);
}

void TestCacheLoadMetricsStayWithinTotal() {
  // Exercise both real reader branches with a monotonic platform clock.
  for (bool large : {false, true}) {
    Fixture fixture;
    fixture.AddPages(large ? 4200 : 2, large ? 1024 : 2);
    fixture.source.AddChapter(1, "Second page", 1);
    fixture.source.SetChapterDocStartPage("chapter.xhtml", 0);
    fixture.source.SetChapterAnchorPage("chapter.xhtml#start", 1);
    fixture.Save();
    MetricsReporter reporter;
    BookContext ctx = fixture.ctx;
    ctx.status_reporter = &reporter;
    Book loaded(ctx);
    if (large)
      dslibris_test_clock_step = 100;
    Require(fixture.Load(&loaded), "load real cache for metrics");
    dslibris_test_clock_step = 1;
    const unsigned long long total = Metric(reporter.load, " total=");
    Check(total > 0, "load metrics use elapsed platform time");
    for (const char *key : {" hdr=", " pages=", " chapters=", " doc_starts=",
                            " anchors=", " images=", " hrefs="})
      Check(Metric(reporter.load, key) <= total,
            "each cache load phase fits within total time");
  }
}
#endif

} // namespace

static void TestPhysicalWriterFallback() {
  BookContext ctx;Book book(ctx);
  for(unsigned p=0;p<8;++p) {
    u32 tokens[4096];for(unsigned i=0;i<4096;++i) tokens[i]=((i+p*4096)*2654435761u)|0x10000u;
    book.AppendPage()->SetBuffer(tokens,4096);
  }
  const std::string path="/tmp/3dslibris-writer-fallback.epc";
  reflow_block_cache::Writer writer;
  refuse_large_array=true;refused_arrays=0;
  Require(writer.Begin(&book,path),"writer falls back to small physical staging");
  refuse_large_array=false;
  Check(refused_arrays==1,"writer really attempted the fallible large staging");
  observe_block_writes=true;largest_block_write=0;
  Require(writer.AppendDocument(0,book.GetPageCount()),"append with 16K staging");
  while(writer.Step()==reflow_block_cache::Pending) {}
  Require(writer.Finish(),"finish with 16K staging");
  while(writer.Step()==reflow_block_cache::Pending) {}
  observe_block_writes=false;
  Check(writer.GetResult()==reflow_block_cache::Complete && largest_block_write==16384,"physical fallback groups writes at 16K");
  Book warm(ctx);reflow_block_cache::Reader reader;
  reader.Begin(&warm,path,0);while(reader.Step()==reflow_block_cache::Pending) {}
  Check(reader.GetResult()==reflow_block_cache::Complete && warm.GetPageCount()==8 && warm.GetPage(7)->GetBuffer()[4095]==(((4095+7*4096)*2654435761u)|0x10000u),"fallback keeps complete payload");
  writer.Abort();refuse_all_arrays=true;
  Check(!writer.Begin(&book,path) && writer.GetResult()==reflow_block_cache::NoMemory,"physical staging OOM is explicit");
  refuse_all_arrays=false;writer.Abort();
  reader.Close();remove(path.c_str());
}

static void TestMobiBlockIdentity() {
  BookContext ctx;
  Book book(ctx);
  const u32 tokens[] = {'M', 0xffffffffU, 0x10000U};
  book.AppendPage()->SetBuffer(tokens, 3);
  const std::string path = "/tmp/3dslibris-mpc27-test.mpc";
  reflow_block_cache::Writer writer;
  Require(writer.Begin(&book, path, reflow_block_cache::Mobi), "begin MPC27");
  Require(writer.AppendDocument(0, 1), "append MPC27");
  while (writer.Step() == reflow_block_cache::Pending) {}
  Require(writer.Finish(), "finish MPC27");
  while (writer.Step() == reflow_block_cache::Pending) {}
  Check(writer.GetResult() == reflow_block_cache::Complete, "MPC27 publishes");
  Book warm(ctx), wrong(ctx);
  reflow_block_cache::Reader reader, epub;
  reader.Begin(&warm, path, 128*1024, false, reflow_block_cache::Mobi);
  while (reader.Step() == reflow_block_cache::Pending) {}
  Check(reader.GetResult() == reflow_block_cache::Complete && warm.GetPageCount()==1 && warm.GetPage(0)->GetBuffer()[1]==0xffffffffU, "MPC27 preserves render tokens");
  epub.Begin(&wrong, path, 128*1024);
  while (epub.Step() == reflow_block_cache::Pending) {}
  Check(epub.GetResult()==reflow_block_cache::Corrupt, "EPC rejects MPC header");
  remove(path.c_str());
}

// Otherwise-valid old payloads must be rejected solely for their layout
// version, before either the complete or resident reader exposes any pages.
static void TestOldBlockLayoutsAreRejected() {
  const struct { reflow_block_cache::Format format; u16 version; } cases[] = {
    {reflow_block_cache::Epub,23},
    {reflow_block_cache::Mobi,27},
    {reflow_block_cache::Fb2,1}
  };
  for (const auto &test : cases) {
    Fixture fixture;
    fixture.AddPages(1);
    const std::string path=fixture.directory+"/old-layout.cache";
    reflow_block_cache::Writer writer;
    Require(writer.Begin(&fixture.source,path,test.format),"begin layout fixture");
    Require(writer.AppendDocument(0,1),"append layout fixture");
    while (writer.Step()==reflow_block_cache::Pending) {}
    Require(writer.Finish(),"finish layout fixture");
    while (writer.Step()==reflow_block_cache::Pending) {}
    Require(writer.GetResult()==reflow_block_cache::Complete,"publish layout fixture");
    FILE *fp=fopen(path.c_str(),"r+b");
    Require(fp!=NULL,"open old layout fixture");
    Require(!fseek(fp,4,SEEK_SET),"seek layout version");
    Require(fwrite(&test.version,1,2,fp)==2,"patch old layout version");
    fclose(fp);
    for (size_t budget : {size_t(0),size_t(128*1024)}) {
      Book loaded(fixture.ctx);
      reflow_block_cache::Reader reader;
      reader.Begin(&loaded,path,budget,false,test.format);
      while (reader.Step()==reflow_block_cache::Pending) {}
      Check(reader.GetResult()==reflow_block_cache::Corrupt && loaded.GetPageCount()==0,
            "old block layout cannot expose pages");
    }
    if (test.format==reflow_block_cache::Epub) {
      Book loaded(fixture.ctx);
      epub_page_cache::LoadSession facade;
      facade.Begin(&loaded,path);
      while (facade.Step()==epub_page_cache::LoadSession::Pending) {}
      Check(facade.GetResult()!=epub_page_cache::LoadSession::Complete &&
                loaded.GetPageCount()==0,"EPUB facade rejects old block layout");
    }
    remove(path.c_str());
  }
}

static void TestEveryEffectiveFontInvalidates() {
  Text text;
  BookContext context; context.text = &text;
  Book book(context);
  const auto params = page_cache_utils::BuildLayoutParams(kBookPath,14,2,0,0,0,12,12,10,36,"");
  const std::string original = epub_page_cache::CachePath(&book,kBookPath,params);
  for (int style=0;style<9;++style) {
    text.font_files[style]="replacement.ttf";
    Check(epub_page_cache::CachePath(&book,kBookPath,params)!=original,
          "every effective style font invalidates persistent layout");
    text.font_files[style].clear();
  }
  for (int index=0;index<8;++index) {
    text.fallback_files[index]="fallback.ttf";
    Check(epub_page_cache::CachePath(&book,kBookPath,params)!=original,
          "every effective fallback invalidates persistent layout");
    text.fallback_files[index].clear();
  }
}

static void TestTextAlignModeInvalidates() {
  Text text;
  int global_mode = 0;
  BookContext context; context.text = &text; context.text_align_mode = &global_mode;
  Book book(context);
  const auto params = page_cache_utils::BuildLayoutParams(kBookPath,14,2,0,0,0,12,12,10,36,"");
  const std::string editorial = epub_page_cache::CachePath(&book,kBookPath,params);
  global_mode = 1;
  const std::string left = epub_page_cache::CachePath(&book,kBookPath,params);
  global_mode = 2;
  const std::string justify = epub_page_cache::CachePath(&book,kBookPath,params);
  Check(editorial != left && left != justify && editorial != justify,
        "global text alignment mode selects a separate persistent layout");
  book.SetStyleTextAlignOverride(0);
  Check(epub_page_cache::CachePath(&book,kBookPath,params) == editorial,
        "a per-book override wins over the global mode in the cache key");
  book.SetStyleTextAlignOverride(-1);
  Check(epub_page_cache::CachePath(&book,kBookPath,params) == justify,
        "clearing the override returns to the global mode");
  global_mode = 9;
  Check(book.GetTextAlignMode() == 0, "out of range modes behave as editorial");
  book.SetStyleTextAlignOverride(7);
  Check(book.GetStyleTextAlignOverride() == -1, "invalid override is dropped");
}

static void TestHyphenationInvalidates() {
  Text text;
  bool hyphenation = true;
  BookContext context; context.text = &text; context.hyphenation = &hyphenation;
  Book book(context);
  const auto params = page_cache_utils::BuildLayoutParams(kBookPath,14,2,0,0,0,12,12,10,36,"");
  // Unknown language: nothing to hyphenate, same layout as hyphenation off.
  const std::string unknown_on = epub_page_cache::CachePath(&book,kBookPath,params);
  hyphenation = false;
  const std::string unknown_off = epub_page_cache::CachePath(&book,kBookPath,params);
  Check(unknown_on == unknown_off, "hyphenation without a supported language shares the layout");
  hyphenation = true;
  book.SetLanguage("es");
  const std::string es_on = epub_page_cache::CachePath(&book,kBookPath,params);
  hyphenation = false;
  const std::string es_off = epub_page_cache::CachePath(&book,kBookPath,params);
  Check(es_on != es_off, "toggling hyphenation selects a separate persistent layout");
  Check(es_off == unknown_off, "hyphenation off ignores the language");
  hyphenation = true;
  book.SetLanguage("en-GB");
  const std::string gb_on = epub_page_cache::CachePath(&book,kBookPath,params);
  Check(gb_on != es_on, "the hyphenation language selects a separate persistent layout");
  book.SetLanguage("en-US");
  Check(epub_page_cache::CachePath(&book,kBookPath,params) != gb_on,
        "en-US and en-GB patterns differ");
  Check(book.HyphenationNeedsLanguage() == false, "a known language needs no wait");
  // Books that declare no usable language can still pick one by hand.
  book.SetLanguage("");
  Check(book.HyphenationNeedsLanguage(), "automatic hyphenation waits for the language");
  book.SetHyphenationOverride("en-gb");
  Check(!book.HyphenationNeedsLanguage(), "a chosen language does not wait for metadata");
  book.SetLanguage("UND");
  Check(epub_page_cache::CachePath(&book,kBookPath,params) == gb_on,
        "a chosen language selects the same layout as the declared one");
  book.SetLanguage("es");
  hyphenation = false;
  Check(epub_page_cache::CachePath(&book,kBookPath,params) == gb_on,
        "a chosen language wins over the metadata and the global switch");
  hyphenation = true;
  book.SetHyphenationOverride("off");
  Check(epub_page_cache::CachePath(&book,kBookPath,params) == es_off,
        "a book can turn hyphenation off");
  book.SetHyphenationOverride("klingon");
  Check(book.GetHyphenationOverride().empty(), "an unknown override becomes automatic");
  Check(epub_page_cache::CachePath(&book,kBookPath,params) == es_on,
        "automatic returns to the declared language");
  Check(page_cache_utils::CompositionVariantToken("").find(":c") == 0,
        "composition rules carry a version tag");
}

int main(int argc, char **argv) {
  TestHyphenationInvalidates();
  TestTextAlignModeInvalidates();
  const std::string selected = argc > 1 ? argv[1] : "all";
  if (argc > 2 || (selected != "all" && selected != "maps" &&
      selected != "maps-load" && selected != "maps-save" &&
      selected != "load-large-pages" && selected != "load-large-search" &&
      selected != "block-counts" && selected != "write-failure" &&
      selected != "metrics")) {
    fprintf(stderr, "usage: %s [all|maps|maps-load|maps-save|load-large-pages|"
                    "load-large-search|block-counts|write-failure|metrics]\n", argv[0]);
    return 2;
  }
  if (selected == "all") {
    TestEveryEffectiveFontInvalidates();
    TestPhysicalWriterFallback();
    TestMobiBlockIdentity();
    TestLongBlockIndexStrings();
    TestBlockCacheRoundtrip();
    TestCooperativeLegacyLoad();
    TestPreviousLayoutCacheIsRejected();
    TestOldBlockLayoutsAreRejected();
  }
  if (selected == "all" || selected == "write-failure")
    TestBufferedWriteFailureRemovesCache();
  if (selected == "all" || selected == "maps" || selected == "maps-load")
    TestNavigationIndicesAreValidated();
  if (selected == "all" || selected == "maps" || selected == "maps-save")
    TestSaveOmitsUnresolvedNavigation();
  if (selected == "all" || selected == "load-large-pages")
    TestLargeCachePreservesEarlierReadFailure(false);
  if (selected == "all" || selected == "load-large-search")
    TestLargeCachePreservesEarlierReadFailure(true);
  if (selected == "all" || selected == "block-counts")
    TestBlockWriterCountsMatchSerializedPages();
#if defined(DSLIBRIS_DEBUG) && defined(DSLIBRIS_TEST_CLOCK)
  if (selected == "all" || selected == "metrics")
    TestCacheLoadMetricsStayWithinTotal();
#endif
  printf("EPUB cache owner: %d failures\n", failures);
  return failures ? 1 : 0;
}
