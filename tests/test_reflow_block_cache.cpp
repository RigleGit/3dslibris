// Writer batching, block fill and old tiny-block compatibility for the shared
// MOBI/FB2 block cache. Pages are deterministic and independent of the parser.
#include "book/bidi_line_order.h"
#include "book/book.h"
#include "book/book_context.h"
#include "book/page.h"
#include "book/page_buffer_utils.h"
#include "formats/common/page_cache_codec.h"
#include "formats/common/reflow_append_policy.h"
#include "formats/common/reflow_block_cache.h"
#include "shared/status_reporter.h"
#include "shared/text_token_constants.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>

#ifdef DSLIBRIS_TEST_CLOCK
long long dslibris_test_clock = 0;
long long dslibris_test_clock_step = 1;
#endif

namespace {
int failures = 0;
void Check(bool ok, const char *label) {
  if (!ok) {
    fprintf(stderr, "FAIL: %s\n", label);
    ++failures;
  }
}
void Require(bool ok, const char *label) {
  if (!ok) {
    fprintf(stderr, "fixture failed: %s\n", label);
    std::exit(1);
  }
}

struct Fixture {
  BookContext ctx;
  Book book;
  std::string directory;
  std::vector<unsigned> lengths;
  unsigned long long total_words = 0;
  Fixture() : book(ctx) {
    char pattern[] = "/tmp/3dslibris-reflow-blocks-XXXXXX";
    Require(mkdtemp(pattern) != NULL, "temporary directory");
    directory = pattern;
  }
  ~Fixture() {
    book.Close();
    DIR *dir = opendir(directory.c_str());
    if (dir) {
      struct dirent *e;
      while ((e = readdir(dir)) != NULL)
        if (e->d_name[0] != '.')
          remove((directory + "/" + e->d_name).c_str());
      closedir(dir);
    }
    rmdir(directory.c_str());
  }
  // Pages of 300-900 tokens that depend on their index only.
  void AddPages(unsigned count) {
    unsigned state = 12345;
    for (unsigned i = 0; i < count; ++i) {
      state = state * 1103515245u + 12345u;
      const unsigned length = 300 + (state >> 16) % 600;
      static const char *const kWords[] = {
          "the ", "and ", "of ", "to ", "in ", "was ", "that ", "with ",
          "book ", "page ", "reader ", "chapter ", "night ", "water ",
          "light ", "house ", "walked ", "slowly ", "through ", "garden "};
      std::vector<u32> text;
      while (text.size() < length) {
        state = state * 1103515245u + 12345u;
        for (const char *w = kWords[(state >> 16) % 20]; *w; ++w)
          text.push_back((u32)*w);
      }
      text.resize(length);
      book.AppendPage()->SetBuffer(text.data(), length);
      lengths.push_back(length);
      total_words += length;
    }
  }
  std::string Path(const char *name) const { return directory + "/" + name; }
};

void Drain(reflow_block_cache::Writer &w) {
  unsigned guard = 0;
  while (w.Step() == reflow_block_cache::Pending && ++guard < 1000000) {
  }
}

// Mirrors ReflowPreparation: pages are produced a few at a time and handed
// over according to the policy. batch == 0 hands every produced batch over
// immediately (the old behavior).
reflow_block_cache::WriterStats WriteBook(Fixture &f, const std::string &path,
                                          unsigned produce_per_step,
                                          unsigned flush_words) {
  reflow_block_cache::Writer w;
  Require(w.Begin(&f.book, path, reflow_block_cache::Mobi), "begin writer");
  const unsigned total = f.book.GetPageCount();
  unsigned written = 0, produced = 0, pending_words = 0;
  while (written < total) {
    const unsigned step_end =
        produced + produce_per_step < total ? produced + produce_per_step : total;
    for (; produced < step_end; ++produced)
      pending_words += f.lengths[produced];
    const bool finished = produced == total;
    if (reflow_append_policy::ShouldAppend(produced - written, pending_words,
                                           finished, false, flush_words)) {
      Require(w.AppendDocument(written, produced), "append document");
      Drain(w);
      Require(w.GetResult() == reflow_block_cache::Ready, "document ready");
      written = produced;
      pending_words = 0;
    }
  }
  Require(w.Finish(), "finish");
  Drain(w);
  Check(w.GetResult() == reflow_block_cache::Complete, "publish complete");
  const reflow_block_cache::WriterStats stats = w.GetStats();
  w.Abort();
  return stats;
}

bool LoadMatches(Fixture &f, const std::string &path) {
  Book loaded(f.ctx);
  reflow_block_cache::Reader reader;
  if (reader.Begin(&loaded, path, 0, false, reflow_block_cache::Mobi) !=
      reflow_block_cache::Pending)
    return false;
  while (reader.Step() == reflow_block_cache::Pending) {
  }
  if (reader.GetResult() != reflow_block_cache::Complete ||
      loaded.GetPageCount() != f.book.GetPageCount())
    return false;
  for (unsigned i = 0; i < loaded.GetPageCount(); ++i) {
    Page *a = loaded.GetPage(i), *b = f.book.GetPage(i);
    if (a->GetLength() != b->GetLength())
      return false;
    for (int j = 0; j < a->GetLength(); ++j)
      if (a->GetBuffer()[j] != b->GetBuffer()[j])
        return false;
  }
  reader.Close();
  loaded.Close();
  return true;
}

void TestBatchingFillsBlocksAndRoundtrips() {
  Fixture f;
  f.AddPages(900); // about 540k tokens: roughly 33 full blocks
  const unsigned full = (unsigned)(f.total_words / reflow_append_policy::kBlockWords);
  const auto tiny = WriteBook(f, f.Path("tiny.mpc"), 8, 0);
  const auto batched = WriteBook(f, f.Path("batched.mpc"), 8,
                                 reflow_append_policy::kDefaultFlushWords);
  Check(tiny.documents == 113, "old behavior: one document per eight pages");
  Check(batched.documents <= f.total_words /
                                 reflow_append_policy::kDefaultFlushWords + 1,
        "batched documents carry several blocks of text");
  Check(batched.blocks <= full + 2 * batched.documents + 1,
        "batched blocks are full except one tail per document and kind");
  Check(tiny.blocks > batched.blocks * 3 / 2,
        "tiny documents produce many more blocks");
  Check(batched.packed_bytes / batched.blocks >
            tiny.packed_bytes / tiny.blocks,
        "average block is larger after batching");
  Check(batched.write_calls <= tiny.write_calls, "no more write calls");
  Check(LoadMatches(f, f.Path("batched.mpc")), "batched cache loads identically");
  Check(LoadMatches(f, f.Path("tiny.mpc")),
        "cache written with many small documents still loads identically");
  struct stat a, b;
  Require(!stat(f.Path("batched.mpc").c_str(), &a) &&
              !stat(f.Path("tiny.mpc").c_str(), &b),
          "stat caches");
  Check(a.st_size <= b.st_size, "batched cache is not larger");
}

void TestPartialLastBlockAndSingleDocument() {
  Fixture f;
  f.AddPages(1); // less than one block
  Check(WriteBook(f, f.Path("one.mpc"), 1, reflow_append_policy::kDefaultFlushWords)
                .blocks == 1,
        "single short page uses one text block (no search block)");
  Check(LoadMatches(f, f.Path("one.mpc")), "single page loads");
  Fixture g;
  g.AddPages(400);
  // Everything in one document, partial tail block.
  const auto all = WriteBook(g, g.Path("all.mpc"), 400, 0);
  Check(all.documents == 1, "single document");
  // Pages never straddle blocks, so each block holds at least kBlockWords
  // minus one page (<= 900 tokens).
  const unsigned long long min_blocks =
      (g.total_words + reflow_append_policy::kBlockWords - 1) /
      reflow_append_policy::kBlockWords;
  Check(all.blocks >= min_blocks &&
            all.blocks <= g.total_words / (reflow_append_policy::kBlockWords - 900) + 1,
        "blocks are full and the partial last block is flushed");
  Check(LoadMatches(g, g.Path("all.mpc")), "single document loads");
}

void TestUncompressedBlocksStayReadable() {
  Fixture f;
  f.AddPages(200);
  const std::string path = f.Path("raw.mpc");
  reflow_block_cache::Writer w;
  Require(w.Begin(&f.book, path, reflow_block_cache::Mobi), "begin");
  w.SetCompress(false);
  Require(w.AppendDocument(0, 200), "append");
  Drain(w);
  Require(w.Finish(), "finish");
  Drain(w);
  Check(w.GetResult() == reflow_block_cache::Complete, "raw publish");
  w.Abort();
  Check(LoadMatches(f, path), "uncompressed blocks load identically");
  WriteBook(f, f.Path("z.mpc"), 200, 0);
  struct stat a, b;
  Require(!stat(path.c_str(), &a) && !stat(f.Path("z.mpc").c_str(), &b), "stat");
  Check(a.st_size > b.st_size, "raw cache is larger than the compressed one");
}

void TestPolicy() {
  using namespace reflow_append_policy;
  Check(!ShouldAppend(0, 0, true, true), "nothing pending never appends");
  Check(!ShouldAppend(5, 1000, false, false), "small batch waits");
  Check(ShouldAppend(5, kDefaultFlushWords, false, false), "full batch flushes");
  Check(ShouldAppend(5, kDefaultFlushWords - 1, false, false) == false,
        "just below the threshold waits");
  Check(ShouldAppend(5, 10, true, false), "end of parse flushes remainder");
  Check(ShouldAppend(5, 10, false, true), "memory pressure flushes early");
  Check(ShouldAppend(kMaxPendingPages, 0, false, false),
        "page bound flushes empty pages");
  Check(ShouldAppend(1, 5000, false, false, 4000), "custom threshold");
}

// Each osGetTime() call advances the stub clock by dslibris_test_clock_step ms,
// so a Step budget translates into a bounded amount of writer work.
void TestWriterSliceHonorsBudget() {
  Fixture f;
  f.AddPages(300);
  auto steps_for = [&](unsigned budget) {
    reflow_block_cache::Writer w;
    Require(w.Begin(&f.book, f.Path("budget.mpc"), reflow_block_cache::Mobi),
            "begin");
    Require(w.AppendDocument(0, 300), "append");
    unsigned steps = 0;
    while (w.Step(budget) == reflow_block_cache::Pending && ++steps < 1000000) {
    }
    Check(w.GetResult() == reflow_block_cache::Ready, "document ready");
    ++steps;
    w.Abort();
    return steps;
  };
#ifdef DSLIBRIS_TEST_CLOCK
  dslibris_test_clock_step = 1;
  const unsigned fine = steps_for(2), coarse = steps_for(200);
  Check(fine > coarse * 4, "a small slice budget yields far more often");
  dslibris_test_clock_step = 0;
  Check(steps_for(25) >= 1, "zero-cost clock still completes");
  dslibris_test_clock_step = 1;
#else
  (void)steps_for;
#endif
}

void TestCancelLeavesNoPartialCache() {
  Fixture f;
  f.AddPages(300);
  reflow_block_cache::Writer w;
  const std::string path = f.Path("cancel.mpc");
  Require(w.Begin(&f.book, path, reflow_block_cache::Mobi), "begin");
  Require(w.AppendDocument(0, 150), "append");
  Drain(w);
  Check(access((path + ".tmp").c_str(), F_OK) == 0, "temporary exists mid-write");
  w.Abort();
  Check(access((path + ".tmp").c_str(), F_OK) != 0, "abort removes the temporary");
  Check(access(path.c_str(), F_OK) != 0, "no cache published");
  // Cancel in the middle of a document: only part drained.
  Require(w.Begin(&f.book, path, reflow_block_cache::Mobi), "begin again");
  Require(w.AppendDocument(0, 300), "append all");
  w.Step();
  w.Abort();
  Check(access((path + ".tmp").c_str(), F_OK) != 0 &&
            access(path.c_str(), F_OK) != 0,
        "mid-document cancel leaves nothing behind");
}

// A relayout rewrites the previous generation in place: the new cache loads
// correctly after growing and shrinking, and an aborted rewrite keeps the
// published cache valid.
void TestRewriteInPlace() {
  const std::string path_suffix = "rewrite.mpc";
  Fixture big;
  big.AddPages(400);
  const std::string path = big.Path(path_suffix.c_str());
  WriteBook(big, path, 50, 0);
  Check(LoadMatches(big, path), "first generation loads");
  Check(access((path + ".bak").c_str(), F_OK) != 0, "no spare after first save");
  struct stat first;
  Require(stat(path.c_str(), &first) == 0, "stat first");
  // Shrink: fewer pages, same path.
  Fixture small;
  small.AddPages(40);
  WriteBook(small, path, 20, 0);
  Check(LoadMatches(small, path), "shrunk generation loads");
  struct stat shrunk, spare;
  Require(stat(path.c_str(), &shrunk) == 0, "stat shrunk");
  Check(shrunk.st_size < first.st_size, "shrunk file is trimmed");
  Require(stat((path + ".bak").c_str(), &spare) == 0, "spare exists");
  Check(spare.st_size == first.st_size, "spare holds the previous generation");
  // Grow again: recycles the spare (larger), still loads.
  WriteBook(big, path, 50, 0);
  Check(LoadMatches(big, path), "regrown generation loads");
  // An interrupted rewrite never replaces the published cache.
  reflow_block_cache::Writer w;
  Require(w.Begin(&small.book, path, reflow_block_cache::Mobi), "begin again");
  Require(w.AppendDocument(0, 20), "append");
  Drain(w);
  w.Abort();
  Check(LoadMatches(big, path), "published cache survives an aborted rewrite");
}

// Idle prefetch loads the missing decode blocks one call at a time, never
// changes the pending request/result, never evicts, and respects the budget.
void TestPrefetchLoadsBlocksWithinBudget() {
  Fixture f;
  f.AddPages(200);
  const std::string path = f.Path("prefetch.mpc");
  WriteBook(f, path, 8, 0); // one document (and block) per eight pages
  {
    Book loaded(f.ctx);
    reflow_block_cache::Reader reader;
    Require(reader.Begin(&loaded, path, 4u * 1024u * 1024u, false,
                         reflow_block_cache::Mobi) ==
                reflow_block_cache::Pending,
            "begin reader");
    while (reader.Step() == reflow_block_cache::Pending) {
    }
    Require(reader.GetResult() == reflow_block_cache::Complete, "page 0 loaded");
    Check(reader.IsReady(0), "page 0 resident");
    const size_t before = reader.ResidentBytes();
    Check(!reader.IsReady(120), "far page not resident yet");
    unsigned calls = 0;
    reflow_block_cache::Prefetch r;
    while ((r = reader.PrefetchResident(120)) ==
               reflow_block_cache::PrefetchWorking &&
           ++calls < 8) {
      Check(!reader.IsReady(120), "no page copy while blocks load");
      Check(reader.GetResult() == reflow_block_cache::Complete,
            "prefetch keeps the result Complete");
      Check(reader.IsReady(0), "pinned page untouched");
    }
    Check(r == reflow_block_cache::PrefetchReady && calls >= 1 && calls <= 2,
          "prefetch loads at most one block per call, then copies the page");
    Check(reader.IsReady(120) && reader.IsReady(0), "target and pinned ready");
    Check(reader.GetResult() == reflow_block_cache::Complete,
          "result still Complete");
    Check(reader.ResidentBytes() > before, "resident bytes grew");
    Page *a = loaded.GetPage(120), *b = f.book.GetPage(120);
    bool same = a->GetLength() == b->GetLength();
    for (int j = 0; same && j < a->GetLength(); ++j)
      same = a->GetBuffer()[j] == b->GetBuffer()[j];
    Check(same, "prefetched page has the cached content");
    Check(reader.PrefetchResident(120) == reflow_block_cache::PrefetchReady,
          "already ready");
    reader.Close();
    loaded.Close();
  }
  {
    // A budget that cannot hold another block: nothing is loaded or evicted.
    Book loaded(f.ctx);
    reflow_block_cache::Reader reader;
    Require(reader.Begin(&loaded, path, 1, false, reflow_block_cache::Mobi) ==
                reflow_block_cache::Pending,
            "begin tiny budget reader");
    while (reader.Step() == reflow_block_cache::Pending) {
    }
    const size_t before = reader.ResidentBytes();
    Check(reader.PrefetchResident(120) == reflow_block_cache::PrefetchNone,
          "over-budget prefetch is refused");
    Check(reader.ResidentBytes() == before && !reader.IsReady(120),
          "refused prefetch loads nothing");
    Check(reader.GetResult() != reflow_block_cache::Pending,
          "refused prefetch leaves no pending request");
    reader.Close();
    loaded.Close();
  }
  {
    // Out-of-range pages and a premature call are refused without side effects.
    Book loaded(f.ctx);
    reflow_block_cache::Reader reader;
    Require(reader.Begin(&loaded, path, 4u * 1024u * 1024u, false,
                         reflow_block_cache::Mobi) ==
                reflow_block_cache::Pending,
            "begin reader 3");
    Check(reader.PrefetchResident(1) == reflow_block_cache::PrefetchNone,
          "no prefetch before the index is read");
    while (reader.Step() == reflow_block_cache::Pending) {
    }
    Check(reader.PrefetchResident(100000) == reflow_block_cache::PrefetchNone,
          "out-of-range page refused");
    Check(reader.GetResult() == reflow_block_cache::Complete,
          "result stays Complete after a refused prefetch");
    reader.Close();
    loaded.Close();
  }
}
} // namespace

// Whatever the writer publishes, the reader must accept: a refused cache means
// the book is laid out again on every opening.
void TestManyChaptersAreReadBack() {
  // Web novels go past 4000 chapters. Above the shared limit only the surplus
  // is left out.
  const unsigned kLimit = 16384;
  const unsigned counts[] = {4001, kLimit, kLimit + 1};
  for (unsigned count : counts) {
    Fixture f;
    f.AddPages(3);
    for (unsigned i = 0; i < count; ++i) {
      const std::string name = "c" + std::to_string(i);
      f.book.AddChapter(i % 3, name, 0);
      f.book.SetChapterDocStartPage(name + ".xhtml", i % 3);
      f.book.SetChapterAnchorPage(name + "#a", i % 3);
    }
    WriteBook(f, f.Path("many.mpc"), 3, 0);
    Book loaded(f.ctx);
    reflow_block_cache::Reader reader;
    reader.Begin(&loaded, f.Path("many.mpc"), 0, false,
                 reflow_block_cache::Mobi);
    while (reader.Step() == reflow_block_cache::Pending) {
    }
    Check(reader.GetResult() == reflow_block_cache::Complete,
          "a cache with many chapters is accepted");
    const size_t kept = count < kLimit ? count : kLimit;
    Check(loaded.GetChapters().size() == kept, "chapters up to the limit");
    Check(loaded.GetChapterDocStartPages().size() == kept,
          "document starts up to the limit");
    // The parser itself keeps 8192 anchors at most.
    Check(loaded.GetChapterAnchorPages().size() ==
              (count < 8192 ? count : 8192),
          "anchors up to the limit");
    if (loaded.GetChapters().size() == kept)
      Check(loaded.GetChapters()[kept - 1].title ==
                "c" + std::to_string(kept - 1),
            "the first chapters are the ones kept");
    reader.Close();
    loaded.Close();
  }
}

// Putting right-to-left lines in drawing order can write a style change again
// on each side of a turn, so a stored page may be longer than the buffer it was
// laid out in. A dense page of alternating scripts and styles.
void TestPageLongerThanPageBufferRoundtrips() {
  std::vector<u32> logical(1, TEXT_PARAGRAPH_RTL);
  // In each line a styled span runs from English into Hebrew, so reordering
  // splits it and every style in it is written twice.
  while (logical.size() < 3900) {
    const u32 open[] = {TEXT_BOLD_ON, TEXT_UNDERLINE_ON, TEXT_UNDERLINE_STYLE,
                        1, TEXT_COLOR, TEXT_COLOR_FLAG | 0x102030};
    const u32 close[] = {TEXT_BOLD_OFF, TEXT_UNDERLINE_OFF, TEXT_COLOR, 0};
    logical.push_back('a');
    logical.push_back(' ');
    logical.insert(logical.end(), open, open + 6);
    logical.push_back('b');
    logical.push_back(' ');
    logical.push_back(0x05D0);
    logical.insert(logical.end(), close, close + 4);
    logical.push_back(' ');
    logical.push_back(0x05D1);
    logical.push_back('\n');
  }
  std::vector<u32> drawn;
  page_search::Events events;
  Require(bidi_line_order::Apply(logical.data(), (int)logical.size(),
                                 page_search::Events(), 12, &drawn, &events),
          "reorder dense page");
  Check(drawn.size() > 4096, "reordered page is longer than the page buffer");

  Fixture f;
  f.book.AppendPage()->SetBuffer(drawn.data(), (int)drawn.size());
  f.lengths.push_back((unsigned)drawn.size());
  f.total_words += drawn.size();
  WriteBook(f, f.Path("long.mpc"), 1, 0);
  Check(LoadMatches(f, f.Path("long.mpc")), "long page loads identically");

  // A page that would not fit a cache is left in reading order instead.
  std::vector<u32> huge;
  while (huge.size() <= page_buffer_utils::kMaxStoredPageWords) {
    huge.push_back(0x05D0);
    huge.push_back(' ');
  }
  Check(!bidi_line_order::Apply(huge.data(), (int)huge.size(),
                                page_search::Events(), 12, &drawn, &events),
        "a page over the stored limit is not rewritten");
}

// A page number past the end in a chapter, a document start or an anchor makes
// the whole cache refused, even with a correct checksum: jumping there would
// leave the book.
void TestPagesPastTheEndAreRefused() {
  Fixture f;
  f.AddPages(3);
  f.book.AddChapter(1, "ChapterMark", 0);
  f.book.SetChapterDocStartPage("DocumentMark", 1);
  f.book.SetChapterAnchorPage("AnchorMark#a", 1);
  WriteBook(f, f.Path("range.mpc"), 3, 0);
  std::string good;
  FILE *fp = fopen(f.Path("range.mpc").c_str(), "rb");
  Require(fp != NULL, "written cache");
  for (int c; (c = fgetc(fp)) != EOF;)
    good.push_back((char)c);
  fclose(fp);
  // The page comes before the text length, and a chapter has a level between.
  const struct {
    const char *text;
    size_t page_before;
  } marks[] = {{"ChapterMark", 5}, {"DocumentMark", 4}, {"AnchorMark#a", 4}};
  for (const auto &mark : marks)
    for (uint16_t page = 2; page <= 3; ++page) {
      std::string bytes = good;
      const size_t at = bytes.rfind(mark.text);
      Require(at != std::string::npos, "mark in the index");
      uint16_t stored = 0;
      memcpy(&stored, &bytes[at - mark.page_before], 2);
      Require(stored == 1, "page of the mark");
      memcpy(&bytes[at - mark.page_before], &page, 2);
      uint64_t index_offset = 0;
      uint32_t index_size = 0;
      memcpy(&index_offset, &bytes[16], 8);
      memcpy(&index_size, &bytes[24], 4);
      const uint32_t crc = (uint32_t)crc32(
          0, (const Bytef *)bytes.data() + index_offset, index_size);
      memcpy(&bytes[28], &crc, 4);
      fp = fopen(f.Path("range.mpc").c_str(), "wb");
      Require(fp && fwrite(bytes.data(), 1, bytes.size(), fp) == bytes.size(),
              "rewrite cache");
      fclose(fp);
      Book loaded(f.ctx);
      reflow_block_cache::Reader reader;
      reader.Begin(&loaded, f.Path("range.mpc"), 0, false,
                   reflow_block_cache::Mobi);
      while (reader.Step() == reflow_block_cache::Pending) {
      }
      Check(reader.GetResult() == (page < 3 ? reflow_block_cache::Complete
                                            : reflow_block_cache::Corrupt),
            mark.text);
      reader.Close();
      loaded.Close();
    }
}

int main() {
  TestPagesPastTheEndAreRefused();
  TestManyChaptersAreReadBack();
  TestPolicy();
  TestUncompressedBlocksStayReadable();
  TestBatchingFillsBlocksAndRoundtrips();
  TestPartialLastBlockAndSingleDocument();
  TestWriterSliceHonorsBudget();
  TestCancelLeavesNoPartialCache();
  TestRewriteInPlace();
  TestPrefetchLoadsBlocksWithinBudget();
  TestPageLongerThanPageBufferRoundtrips();
  if (failures)
    fprintf(stderr, "%d failure(s)\n", failures);
  return failures ? 1 : 0;
}
