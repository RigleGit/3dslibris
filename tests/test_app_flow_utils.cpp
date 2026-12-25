#include "shared/app_flow_utils.h"

#include <cstdio>
#include <cstdlib>
#include <list>
#include <string>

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

template <typename T>
void ExpectEq(const char *label, const T &actual, const T &expected) {
  if (!(actual == expected)) {
    Fail(std::string(label) + ": expected equality");
  }
}

void ExpectFloatEq(const char *label, float actual, float expected) {
  const float delta = actual - expected;
  if (delta < -0.0001f || delta > 0.0001f) {
    Fail(std::string(label) + ": expected float equality");
  }
}

void TestDetectBookFormat() {
  const struct {
    const char *filename;
    format_t format;
  } cases[] = {
      {"book.epub", FORMAT_EPUB},
      {"BOOK.EPUB", FORMAT_EPUB},
      {"folder/book.EpUb", FORMAT_EPUB},
      {"book.txt", FORMAT_XHTML},
      {"notes.md", FORMAT_XHTML},
      {"notes.markdown", FORMAT_XHTML},
      {"book.mobi", FORMAT_XHTML},
      {"book.prc", FORMAT_XHTML},
      {"BOOK.AZW", FORMAT_XHTML},
      {"book.azw3", FORMAT_XHTML},
      {"BOOK.AZW3", FORMAT_XHTML},
      {"book.azw33", FORMAT_UNDEF},
      {"book.zip", FORMAT_UNDEF},
      {"book.fb2", FORMAT_XHTML},
      {"book.fbz", FORMAT_XHTML},
      {"Book.FB2.ZIP", FORMAT_XHTML},
      {"book.rtf", FORMAT_XHTML},
      {"book.odt", FORMAT_XHTML},
      {"book.docx", FORMAT_XHTML},
      {"BOOK.DOCX", FORMAT_XHTML},
      {"book.docm", FORMAT_XHTML},
      {"book.dotx", FORMAT_XHTML},
      {"BOOK.DOTM", FORMAT_XHTML},
      {"book.doc", FORMAT_UNDEF},
      {"book.dot", FORMAT_UNDEF},
      {"BOOK.FB2", FORMAT_XHTML},
      {"BOOK.MARKDOWN", FORMAT_XHTML},
      {"book.pdf", FORMAT_PDF},
      {"book.xps", FORMAT_PDF},
      {"book.oxps", FORMAT_PDF},
      {"BOOK.XPS", FORMAT_PDF},
      {"BOOK.OXPS", FORMAT_PDF},
      {"comic.cbz", FORMAT_CBZ},
      {"COMIC.CBZ", FORMAT_CBZ},
      {"comic.cbr", FORMAT_UNDEF},
      {"scan.djvu", FORMAT_CBZ},
      {"SCAN.DJVU", FORMAT_CBZ},
      {"scan.djv", FORMAT_CBZ},
      {"scan.djvux", FORMAT_UNDEF},
      {"scan.djvu.bak", FORMAT_UNDEF},
      {"book.xhtml", FORMAT_UNDEF},
      {"book.html", FORMAT_UNDEF},
      {"book.xml", FORMAT_UNDEF},
      {"book.epub.bak", FORMAT_UNDEF},
      {"folder.epub/chapter", FORMAT_UNDEF},
      {"folder.epub/", FORMAT_UNDEF},
      {".epub", FORMAT_EPUB},
      {"book.", FORMAT_UNDEF},
      {"book", FORMAT_UNDEF},
      {"", FORMAT_UNDEF},
      {nullptr, FORMAT_UNDEF},
  };
  for (const auto &entry : cases)
    ExpectEq(entry.filename ? entry.filename : "null filename",
             app_flow_utils::DetectBookFormat(entry.filename), entry.format);
  ExpectTrue("cbz support enabled", app_flow_utils::CbzSupportEnabled());
}

void TestMuPdfDocumentKindHelpers() {
  using app_flow_utils::MuPdfDocumentKind;

  ExpectEq("pdf kind",
           app_flow_utils::DetectMuPdfDocumentKind("book.pdf"),
           MuPdfDocumentKind::Pdf);
  ExpectEq("xps kind",
           app_flow_utils::DetectMuPdfDocumentKind("book.xps"),
           MuPdfDocumentKind::Xps);
  ExpectEq("oxps kind",
           app_flow_utils::DetectMuPdfDocumentKind("book.oxps"),
           MuPdfDocumentKind::Xps);
  ExpectEq("cbz not a mupdf kind anymore",
           app_flow_utils::DetectMuPdfDocumentKind("comic.cbz"),
           MuPdfDocumentKind::Unknown);
  ExpectEq("cbr kind unknown",
           app_flow_utils::DetectMuPdfDocumentKind("comic.cbr"),
           MuPdfDocumentKind::Unknown);

  ExpectEq("pdf label",
           std::string(app_flow_utils::GetMuPdfDocumentLabel(
               MuPdfDocumentKind::Pdf)),
           std::string("PDF"));
  ExpectEq("xps label",
           std::string(app_flow_utils::GetMuPdfDocumentLabel(
               MuPdfDocumentKind::Xps)),
           std::string("XPS"));
  ExpectEq("unknown label",
           std::string(app_flow_utils::GetMuPdfDocumentLabel(
               MuPdfDocumentKind::Unknown)),
           std::string("MuPDF"));

  ExpectFloatEq("pdf base zoom",
                app_flow_utils::GetMuPdfReadingBaseZoom(
                    MuPdfDocumentKind::Pdf),
                1.0f);
  ExpectFloatEq("xps base zoom",
                app_flow_utils::GetMuPdfReadingBaseZoom(
                    MuPdfDocumentKind::Xps),
                1.0f);
  ExpectFloatEq("unknown base zoom",
                app_flow_utils::GetMuPdfReadingBaseZoom(
                    MuPdfDocumentKind::Unknown),
                1.0f);

  ExpectFalse("pdf final render disabled",
              app_flow_utils::MuPdfWantsFinalQualityRender(
                  MuPdfDocumentKind::Pdf));
  ExpectFalse("xps final render disabled",
              app_flow_utils::MuPdfWantsFinalQualityRender(
                  MuPdfDocumentKind::Xps));
  ExpectFalse("unknown no final render",
              app_flow_utils::MuPdfWantsFinalQualityRender(
                  MuPdfDocumentKind::Unknown));
  ExpectFalse("pdf prefetch disabled",
              app_flow_utils::MuPdfShouldPrefetchAdjacent(
                  MuPdfDocumentKind::Pdf));
  ExpectFalse("xps prefetch disabled",
              app_flow_utils::MuPdfShouldPrefetchAdjacent(
                  MuPdfDocumentKind::Xps));
  ExpectFalse("unknown no prefetch",
              app_flow_utils::MuPdfShouldPrefetchAdjacent(
                  MuPdfDocumentKind::Unknown));
}

void TestShouldIndexBookFilename() {
  ExpectTrue("regular epub indexed",
             app_flow_utils::ShouldIndexBookFilename("book.epub"));
  ExpectFalse("dotfile skipped",
              app_flow_utils::ShouldIndexBookFilename(".hidden.epub"));
  ExpectTrue("pdf indexed",
             app_flow_utils::ShouldIndexBookFilename("notes.pdf"));
  ExpectTrue("xps indexed",
             app_flow_utils::ShouldIndexBookFilename("notes.xps"));
  ExpectTrue("cbz indexed",
             app_flow_utils::ShouldIndexBookFilename("comic.cbz"));
  ExpectFalse("empty skipped", app_flow_utils::ShouldIndexBookFilename(""));
}

void TestSupportsMetadataIndexing() {
  ExpectTrue("epub metadata indexing",
             app_flow_utils::SupportsMetadataIndexing(FORMAT_EPUB));
  ExpectTrue("mupdf metadata indexing",
             app_flow_utils::SupportsMetadataIndexing(FORMAT_PDF));
  ExpectFalse("cbz metadata indexing disabled in v1",
              app_flow_utils::SupportsMetadataIndexing(FORMAT_CBZ));
  ExpectFalse("xhtml-like no metadata indexing",
              app_flow_utils::SupportsMetadataIndexing(FORMAT_XHTML));
  ExpectFalse("unsupported no metadata indexing",
              app_flow_utils::SupportsMetadataIndexing(FORMAT_UNDEF));
}

void TestShouldReopenBookOnStartup() {
  ExpectTrue("enabled with current book reopens",
             app_flow_utils::ShouldReopenBookOnStartup(true, true));
  ExpectFalse("disabled with current book stays in library",
              app_flow_utils::ShouldReopenBookOnStartup(false, true));
  ExpectFalse("enabled without current book stays in library",
              app_flow_utils::ShouldReopenBookOnStartup(true, false));
}

void TestSdmcToArchiveRelPath() {
  ExpectEq("sdmc prefix stripped",
           app_flow_utils::SdmcToArchiveRelPath("sdmc:/3ds/3dslibris/book"),
           std::string("/3ds/3dslibris/book"));
  ExpectEq("empty suffix maps root",
           app_flow_utils::SdmcToArchiveRelPath("sdmc:"), std::string("/"));
  ExpectEq("plain relative path gets slash",
           app_flow_utils::SdmcToArchiveRelPath("books/sample.epub"),
           std::string("/books/sample.epub"));
}

void TestNeedsBookRelayout() {
  ExpectFalse("no pages no relayout",
              app_flow_utils::NeedsBookRelayout(0, 4u, 5u, false));
  ExpectTrue("layout revision mismatch",
             app_flow_utils::NeedsBookRelayout(12, 4u, 5u, false));
  ExpectTrue("mobi refresh forces relayout",
             app_flow_utils::NeedsBookRelayout(12, 5u, 5u, true));
  ExpectFalse("matching revision no refresh",
              app_flow_utils::NeedsBookRelayout(12, 5u, 5u, false));
}

void TestFindBookmarkJumpTarget() {
  using app_flow_utils::BookmarkJumpDirection;
  using app_flow_utils::BookmarkJumpResult;

  std::list<unsigned short> bookmarks;
  bookmarks.push_back(2);
  bookmarks.push_back(10);
  bookmarks.push_back(20);

  BookmarkJumpResult next = app_flow_utils::FindBookmarkJumpTarget(
      bookmarks, 5, BookmarkJumpDirection::Next);
  ExpectTrue("next found", next.found);
  ExpectEq("next page", next.page, (unsigned short)10);

  BookmarkJumpResult prev = app_flow_utils::FindBookmarkJumpTarget(
      bookmarks, 12, BookmarkJumpDirection::Previous);
  ExpectTrue("previous found", prev.found);
  ExpectEq("previous page", prev.page, (unsigned short)10);

  BookmarkJumpResult wrap_next = app_flow_utils::FindBookmarkJumpTarget(
      bookmarks, 25, BookmarkJumpDirection::Next);
  ExpectTrue("wrap next found", wrap_next.found);
  ExpectEq("wrap next page", wrap_next.page, (unsigned short)2);

  BookmarkJumpResult wrap_prev = app_flow_utils::FindBookmarkJumpTarget(
      bookmarks, 1, BookmarkJumpDirection::Previous);
  ExpectTrue("wrap previous found", wrap_prev.found);
  ExpectEq("wrap previous page", wrap_prev.page, (unsigned short)20);

  BookmarkJumpResult none = app_flow_utils::FindBookmarkJumpTarget(
      std::list<unsigned short>(), 5, BookmarkJumpDirection::Next);
  ExpectFalse("empty bookmarks no target", none.found);
}

void TestDecideChaptersView() {
  using app_flow_utils::ChaptersViewReason;

  app_flow_utils::ChaptersViewDecision no_book =
      app_flow_utils::DecideChaptersView(false, FORMAT_UNDEF,
                                         false, false, 0);
  ExpectFalse("no book does not open chapters", no_book.open_chapters);
  ExpectFalse("no book does not queue toc", no_book.queue_toc_resolve);
  ExpectEq("no book reason", no_book.reason,
           ChaptersViewReason::NoCurrentBook);

  app_flow_utils::ChaptersViewDecision epub_needs_toc =
      app_flow_utils::DecideChaptersView(true, FORMAT_EPUB, false,
                                         false, 0);
  ExpectFalse("epub without toc does not open chapters yet",
              epub_needs_toc.open_chapters);
  ExpectTrue("epub without toc queues resolve", epub_needs_toc.queue_toc_resolve);
  ExpectEq("epub without toc reason", epub_needs_toc.reason,
           ChaptersViewReason::NoChapters);

  app_flow_utils::ChaptersViewDecision epub_fallback_chapters =
      app_flow_utils::DecideChaptersView(true, FORMAT_EPUB, false,
                                         false, 12);
  ExpectTrue("epub fallback chapters open", epub_fallback_chapters.open_chapters);
  ExpectTrue("epub fallback chapters queue resolve",
             epub_fallback_chapters.queue_toc_resolve);
  ExpectEq("epub fallback chapters reason", epub_fallback_chapters.reason,
           ChaptersViewReason::OpenChapters);

  app_flow_utils::ChaptersViewDecision epub_known_toc =
      app_flow_utils::DecideChaptersView(true, FORMAT_EPUB, true,
                                         false, 12);
  ExpectTrue("epub known toc opens", epub_known_toc.open_chapters);
  ExpectFalse("epub known toc does not queue resolve",
              epub_known_toc.queue_toc_resolve);
  ExpectEq("epub known toc reason", epub_known_toc.reason,
           ChaptersViewReason::OpenChapters);

  app_flow_utils::ChaptersViewDecision empty_after_try =
      app_flow_utils::DecideChaptersView(true, FORMAT_EPUB, false,
                                         true, 0);
  ExpectFalse("no chapters after toc attempt stays out",
              empty_after_try.open_chapters);
  ExpectFalse("no chapters after toc attempt does not queue again",
              empty_after_try.queue_toc_resolve);
  ExpectEq("no chapters after toc attempt reason", empty_after_try.reason,
           ChaptersViewReason::NoChapters);

  app_flow_utils::ChaptersViewDecision has_chapters =
      app_flow_utils::DecideChaptersView(true, FORMAT_XHTML, false,
                                         true, 3);
  ExpectTrue("chapters open", has_chapters.open_chapters);
  ExpectFalse("chapters do not queue toc", has_chapters.queue_toc_resolve);
  ExpectEq("chapters reason", has_chapters.reason,
           ChaptersViewReason::OpenChapters);
}

void TestComputeStatusSnapshot() {
  using app_flow_utils::StatusSnapshot;
  using app_flow_utils::StatusSnapshotInput;

  StatusSnapshot normal = app_flow_utils::ComputeStatusSnapshot(
      StatusSnapshotInput{reinterpret_cast<const Book *>(1), 2, 10, false,
                          nullptr, 0});
  ExpectTrue("normal has progress", normal.has_progress);
  ExpectEq("normal draw page count", normal.draw_page_count, 10);
  ExpectEq("normal percent tenths", normal.percent_tenths, 222);
  ExpectEq("normal lock book", normal.next_locked_book,
           reinterpret_cast<const Book *>(1));
  ExpectEq("normal lock pagecount", normal.next_locked_pagecount, 0);

  StatusSnapshot deferred = app_flow_utils::ComputeStatusSnapshot(
      StatusSnapshotInput{reinterpret_cast<const Book *>(2), 3, 5, true,
                          reinterpret_cast<const Book *>(2), 0});
  ExpectFalse("deferred hides progress", deferred.has_progress);
  ExpectEq("deferred uses live count as initial lock",
           deferred.next_locked_pagecount, 5);
  ExpectEq("deferred keeps book lock", deferred.next_locked_book,
           reinterpret_cast<const Book *>(2));

  StatusSnapshot deferred_grow = app_flow_utils::ComputeStatusSnapshot(
      StatusSnapshotInput{reinterpret_cast<const Book *>(2), 7, 5, true,
                          reinterpret_cast<const Book *>(2), 5});
  ExpectEq("deferred lock follows current page", deferred_grow.next_locked_pagecount,
           8);

  StatusSnapshot changed_book = app_flow_utils::ComputeStatusSnapshot(
      StatusSnapshotInput{reinterpret_cast<const Book *>(3), 0, 4, true,
                          reinterpret_cast<const Book *>(2), 9});
  ExpectEq("book change resets lock then seeds live count",
           changed_book.next_locked_pagecount, 4);
  ExpectEq("book change updates lock book", changed_book.next_locked_book,
           reinterpret_cast<const Book *>(3));

  StatusSnapshot no_book = app_flow_utils::ComputeStatusSnapshot(
      StatusSnapshotInput{nullptr, 0, 0, false, reinterpret_cast<const Book *>(4),
                          7});
  ExpectFalse("no book no progress", no_book.has_progress);
  ExpectEq("no book clears lock book", no_book.next_locked_book,
           static_cast<const Book *>(nullptr));
  ExpectEq("no book clears lock pagecount", no_book.next_locked_pagecount, 0);
}

} // namespace

static void TestIsPageBookmarked() {
  std::list<unsigned short> none;
  ExpectFalse("empty list", app_flow_utils::IsPageBookmarked(none, 5));
  std::list<unsigned short> marks;
  marks.push_back(2);
  marks.push_back(5);
  marks.push_back(9);
  ExpectTrue("bookmarked", app_flow_utils::IsPageBookmarked(marks, 5));
  ExpectFalse("other page", app_flow_utils::IsPageBookmarked(marks, 4));
}

int main() {
  TestIsPageBookmarked();
  TestDetectBookFormat();
  TestMuPdfDocumentKindHelpers();
  TestShouldIndexBookFilename();
  TestSupportsMetadataIndexing();
  TestShouldReopenBookOnStartup();
  TestSdmcToArchiveRelPath();
  TestNeedsBookRelayout();
  TestFindBookmarkJumpTarget();
  TestDecideChaptersView();
  TestComputeStatusSnapshot();
  return 0;
}
