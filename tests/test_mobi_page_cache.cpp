#include "book/book.h"
#include "book/book_context.h"
#include "book/page.h"
#include "formats/common/page_cache_utils.h"
#include "formats/common/reflow_block_cache.h"
#include "formats/mobi/mobi_page_cache.h"
#include "file_write_failure_utils.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <unistd.h>

namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

void ExpectTrue(const char *label, bool value) {
  if (!value)
    Fail(std::string(label) + ": expected true");
}

void ExpectFalse(const char *label, bool value) {
  if (value)
    Fail(std::string(label) + ": expected false");
}

void ExpectEq(const char *label, int actual, int expected) {
  if (actual != expected) {
    Fail(std::string(label) + ": expected " + std::to_string(expected) +
         ", got " + std::to_string(actual));
  }
}

void ExpectEqString(const char *label, const std::string &actual,
                    const std::string &expected) {
  if (actual != expected) {
    Fail(std::string(label) + ": expected '" + expected + "', got '" +
         actual + "'");
  }
}

static const char *kCacheBookPath =
    "/tmp/3dslibris_mobi_cache_roundtrip_book.mobi";
static const int kCachePx = 14;
static const int kCacheLS = 2;
static const int kCachePS = 0;
static const int kCachePI = 0;
static const int kCacheOri = 0;
static const int kCacheMl = 12;
static const int kCacheMr = 12;
static const int kCacheMt = 10;
static const int kCacheMb = 36;
static const bool kLineWrapFix = true;

Book *MakeMobiBook() {
  BookContext ctx;
  Book *book = new Book(ctx);
  book->SetFolderName("/tmp");
  book->SetFileName("3dslibris_mobi_cache_roundtrip_book.mobi");
  book->format = FORMAT_XHTML;
  book->SetMobiLineWrapFix(kLineWrapFix);
  return book;
}

std::string CacheFilePath(const char *cache_dir) {
  // Persistent identity of the fixture's layout (includes paragraph composition
  // vB), independent of the builder used by production.
  return std::string(cache_dir) + "/9789f63d7b18c4bc.mpc";
}

void AddPages(Book *book) {
  Page *page0 = book->AppendPage();
  const uint32_t first[] = {'M', 'O', 'B', 'I'};
  page0->SetBuffer(first, 4);
  page_search::Events events;
  page_search::Annotate(events, 1, page_search::Skip);
  page0->SetSearchEvents(events);

  Page *page1 = book->AppendPage();
  const uint32_t second[] = {'c', 'a', 'c', 'h', 'e'};
  page1->SetBuffer(second, 5);
  page_search::Events rtl;
  page_search::Annotate(rtl, 1, page_search::RtlStart);
  page_search::Annotate(rtl, 3, page_search::RtlEnd);
  page1->SetSearchEvents(rtl);
}

std::string CachePath(Book *book) {
  return mobi_page_cache::CachePath(
      book, kCacheBookPath,
      page_cache_utils::BuildLayoutParams(kCacheBookPath, kCachePx, kCacheLS,
                                          kCachePS, kCachePI, kCacheOri,
                                          kCacheMl, kCacheMr, kCacheMt,
                                          kCacheMb, nullptr));
}

bool SaveBlocks(Book *book, const std::string &path) {
  reflow_block_cache::Writer writer;
  if (!writer.Begin(book, path, reflow_block_cache::Mobi) ||
      !writer.AppendDocument(0, book->GetPageCount()))
    return false;
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  if (!writer.Finish())
    return false;
  while (writer.Step() == reflow_block_cache::Pending) {
  }
  return writer.GetResult() == reflow_block_cache::Complete;
}

void TestBufferedWriteFailureRemovesCache() {
  char cache_dir[] = "/tmp/3dslibris-mobi-write-failure-XXXXXX";
  ExpectTrue("create write-failure cache directory", mkdtemp(cache_dir) != nullptr);
  Book *book = MakeMobiBook();
  book->SetTitle("MOBI Cache Title");
  AddPages(book);
  book->AddChapter(1, "Cached Chapter", 0);
  book->SetTocConfidence(TOC_QUALITY_MIXED, 2, 1, 0);
  const std::string path = std::string(cache_dir) + "/write.mpc";
  ExpectTrue("run save with a real file-size limit",
             file_write_failure::Run([&]() { SaveBlocks(book, path); }));
  ExpectFalse("failed write never publishes an incomplete MOBI cache",
              access(path.c_str(), F_OK) == 0);
  ExpectTrue("save works after a write failure", SaveBlocks(book, path));
  Book *loaded = MakeMobiBook();
  reflow_block_cache::Reader reader;
  reader.Begin(loaded, path, 0, false, reflow_block_cache::Mobi);
  while (reader.Step() == reflow_block_cache::Pending) {
  }
  ExpectTrue("MOBI cache can be reopened after a write failure",
             reader.GetResult() == reflow_block_cache::Complete &&
                 loaded->GetPageCount() == 2 &&
                 loaded->GetChapters().size() == 1);
  reader.Close();
  delete loaded;
  delete book;
  remove(path.c_str());
  rmdir(cache_dir);
}

void TestCacheIdentityIsStable() {
  mobi_page_cache::SetCacheDirForTest("/cache/mobi");
  Book *book = MakeMobiBook();
  ExpectEqString("cache identity is stable", CachePath(book),
                 CacheFilePath("/cache/mobi"));
  delete book;
  mobi_page_cache::SetCacheDirForTest(nullptr);
}

} // namespace

int main() {
  TestBufferedWriteFailureRemovesCache();
  TestCacheIdentityIsStable();
  return 0;
}
