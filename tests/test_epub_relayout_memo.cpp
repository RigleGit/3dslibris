#include "formats/epub/epub_relayout_memo_utils.h"
#include "test_assert.h"

#include <memory>

using namespace epub_relayout_memo;

static Identity Make(const char *path, long long size, long long mtime) {
  Identity id;
  id.path = path;
  id.size = size;
  id.mtime = mtime;
  return id;
}

int main() {
  // Identity: same path + size + mtime only.
  const Identity a = Make("sdmc:/b/novel.epub", 3626796, 1700000000);
  test::ExpectTrue("same", a.Matches(Make("sdmc:/b/novel.epub", 3626796, 1700000000)));
  test::ExpectFalse("size", a.Matches(Make("sdmc:/b/novel.epub", 3626797, 1700000000)));
  test::ExpectFalse("mtime", a.Matches(Make("sdmc:/b/novel.epub", 3626796, 1700000001)));
  test::ExpectFalse("path", a.Matches(Make("sdmc:/b/other.epub", 3626796, 1700000000)));
  test::ExpectFalse("empty never matches", Identity().Matches(Identity()));
  test::ExpectFalse("unstatted", Make("x", -1, 0).Matches(Make("x", -1, 0)));
  test::ExpectTrue("zero mtime ok", Make("x", 5, 0).Matches(Make("x", 5, 0)));

  // Budget: a quarter of the residency window; zero disables.
  test::ExpectEqU("new 3ds budget", (unsigned)ByteBudget(2u * 1024 * 1024), 512u * 1024);
  test::ExpectEqU("old 3ds budget", (unsigned)ByteBudget(512u * 1024), 128u * 1024);
  test::ExpectTrue("fits", WithinBudget(100, 128u * 1024));
  test::ExpectTrue("exact", WithinBudget(128u * 1024, 128u * 1024));
  test::ExpectFalse("over", WithinBudget(128u * 1024 + 1, 128u * 1024));
  test::ExpectFalse("disabled", WithinBudget(0, ByteBudget(0)));

  // Pressure threshold.
  test::ExpectTrue("pressure", UnderMemoryPressure(7ULL * 1024 * 1024));
  test::ExpectFalse("no pressure", UnderMemoryPressure(8ULL * 1024 * 1024));

  // Estimates grow with content.
  ImageMap images;
  const size_t empty = EstimateImages(images);
  images["OEBPS/a.jpg"].width = 10;
  test::ExpectTrue("image estimate grows", EstimateImages(images) > empty);
  TocMemo toc;
  const size_t toc0 = EstimateToc(toc);
  toc_entry_t e;
  e.href = "a.xhtml";
  e.title = "A";
  e.level = 0;
  toc.entries.push_back(e);
  test::ExpectTrue("toc estimate grows", EstimateToc(toc) > toc0);

  // Slot: Clear drops the payload, the byte count and the active image map.
  std::shared_ptr<int> payload(new int(7));
  std::weak_ptr<int> watch = payload;
  Slot() = payload;
  payload.reset();
  SlotBytes() = 4096;
  ActiveImages() = &images;
  test::ExpectFalse("slot holds payload", watch.expired());
  Clear();
  test::ExpectTrue("slot freed", watch.expired());
  test::ExpectEqU("bytes reset", (unsigned)SlotBytes(), 0u);
  test::ExpectTrue("active images reset", ActiveImages() == NULL);

  printf("test_epub_relayout_memo OK\n");
  return 0;
}
