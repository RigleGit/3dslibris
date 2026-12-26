#include <algorithm>
#include "formats/epub/epub_package_toc_utils.h"
#include "book/book.h"
#include "book/book_context.h"
#include "book/page.h"
#include "formats/epub/epub_parser.h"
#include "formats/epub/epub_preparation.h"
#include "formats/epub/epub_relayout_memo_utils.h"
#include "expat.h"
#include "formats/epub/epub_page_cache.h"
#include "formats/common/page_text_extract_utils.h"
#include "shared/text_token_constants.h"
#include "shared/app_flow_utils.h"
#include "ui/text.h"
#include "book_inline_image_stub_test_api.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <unistd.h>
#include <dirent.h>
#include <vector>
#include <zlib.h>

#undef unzLocateFile
extern "C" int unzLocateFile(unzFile, const char *, int);
static bool observe_toc_locates = false;
static unsigned toc_locates = 0;
extern "C" int ObserveTocLocate(unzFile file, const char *name, int cases) {
  if (observe_toc_locates) ++toc_locates;
  return unzLocateFile(file, name, cases);
}

#ifndef TEST_FIXTURES_DIR
#define TEST_FIXTURES_DIR "tests/fixtures"
#endif

namespace {
bool g_reject_nothrow_allocations = false;
unsigned g_rejected_nothrow_allocations = 0;
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  if (g_reject_nothrow_allocations) {
    ++g_rejected_nothrow_allocations;
    return nullptr;
  }
  return ::operator new(size);
}

namespace {

static int g_pass = 0;
static int g_fail = 0;

[[noreturn]] void Fail(const char *label, const char *reason) {
  fprintf(stderr, "FAIL %s: %s\n", label, reason);
  g_fail++;
  std::exit(1);
}

void ExpectTrue(const char *label, bool v) {
  if (!v) Fail(label, "expected true");
  g_pass++;
}

void ExpectFalse(const char *label, bool v) {
  if (v) Fail(label, "expected false");
  g_pass++;
}

void ExpectGt(const char *label, int actual, int threshold) {
  if (actual <= threshold) {
    char buf[128];
    snprintf(buf, sizeof(buf), "expected > %d, got %d", threshold, actual);
    Fail(label, buf);
  }
  g_pass++;
}

struct TestCtx {
  Text text;
  BookContext ctx;

  TestCtx() {
    ctx.text = &text;
    ctx.prefs = nullptr;
    ctx.status_reporter = nullptr;
    ctx.paragraph_spacing = nullptr;
    ctx.paragraph_indent = nullptr;
    ctx.orientation = nullptr;
    ctx.draw_background = nullptr;
    ctx.draw_background_user_data = nullptr;
    ctx.draw_top_background = nullptr;
    ctx.draw_top_background_user_data = nullptr;
    ctx.on_spine_progress = nullptr;
    ctx.on_spine_progress_user_data = nullptr;
  }
};

Book *MakeEpubBook(const char *folder, const char *filename) {
  static TestCtx tc;
  Book *book = new Book(tc.ctx);
  book->SetFolderName(folder);
  book->SetFileName(filename);
  book->format = FORMAT_EPUB;
  return book;
}

// Open helper: PrepareForOpen + epub_parser::Open directly.
// Does NOT go through book_parser.cpp, avoiding the full format dispatch table.
uint8_t EpubOpen(Book *book) {
  book->PrepareForOpen();
  std::string path = std::string(book->GetFolderName()) + "/" +
                     std::string(book->GetFileName());
  return epub_parser::Open(book, path);
}

void TestEmbeddedStylesFromReportedEpub() {
  TestCtx tc;
  Book book(tc.ctx);
  book.SetFolderName(TEST_FIXTURES_DIR "/books");
  book.SetFileName("embedded-styles.epub");
  book.format = FORMAT_EPUB;
  ExpectFalse("embedded styles EPUB opens", EpubOpen(&book) != 0);
  bool centered = false, right = false;
  for (int i = 0; i < book.GetPageCount(); ++i) {
    Page *page = book.GetPage(i);
    for (int j = 0; j < page->GetLength(); ++j) {
      centered |= page->GetBuffer()[j] == TEXT_PARAGRAPH_CENTER;
      right |= page->GetBuffer()[j] == TEXT_PARAGRAPH_RIGHT;
    }
  }
  ExpectTrue("real EPUB embedded center reaches page tokens", centered);
  ExpectTrue("real EPUB embedded right reaches page tokens", right);
  book.Close();
}

void TestStylesheetLinksAreDecodedOnce() {
  const std::string path = getenv("TEST_EPUB_CSS_PATH");
  const size_t slash = path.find_last_of('/');
  Book *book = MakeEpubBook(path.substr(0, slash).c_str(),
                            path.substr(slash + 1).c_str());
  ExpectTrue("encoded CSS links EPUB opens", EpubOpen(book) == 0);
  std::string text;
  for (int i = 0; i < book->GetPageCount(); ++i)
    for (const auto &line :
         page_text_extract_utils::ExtractTextLinesFromPage(book->GetPage(i)))
      text += line;
  ExpectTrue("text reaches the pages", text.find("SHOWN") != std::string::npos);
  ExpectTrue("stylesheet with %20 in its link applies",
             text.find("HIDDENSPACE") == std::string::npos);
  ExpectTrue("stylesheet with %2520 in its link applies",
             text.find("HIDDENPERCENT") == std::string::npos);
  book->Close();
  delete book;
}

// Number of argument words that follow a drawing/style token. They carry
// sizes, ids or colours and must never be mistaken for glyphs.
int TokenPayloadWords(u32 c) {
  switch (c) {
  case TEXT_HR_BOUNDS: return 2;
  case TEXT_IMAGE: case TEXT_IMAGE_ALIGN: case TEXT_IMAGE_AUTHOR_WIDTH:
  case TEXT_LINE_START_X: case TEXT_FONT_SIZE: case TEXT_RTL_LINE_PX:
  case TEXT_LINK_START: case TEXT_UNDERLINE_STYLE:
  case TEXT_COLOR: case TEXT_BG_COLOR: return 1;
  default: return 0;
  }
}

// Per-screen count of drawable glyphs/images in a page token buffer. Argument
// words are skipped; images and rules count as content.
void CountVisibleByScreen(Page *page, int out[2]) {
  out[0] = out[1] = 0;
  int screen = 0;
  const u32 *b = page->GetBuffer();
  const int len = page->GetLength();
  for (int i = 0; i < len; ++i) {
    const u32 c = b[i];
    if (c == TEXT_SCREEN_BREAK) { screen = 1; continue; }
    if (c == TEXT_IMAGE || c == TEXT_HR) out[screen]++;
    const int skip = TokenPayloadWords(c);
    if (skip) { i += skip; continue; }
    if (c == TEXT_IMAGE_LEADING_PARAGRAPH ||
        c == TEXT_IMAGE_FIGURE_WITH_CAPTION) continue;
    if (c > 0x20 && c < 0x110000) out[screen]++;
  }
}

// Index of the first page with no visible content on either screen, or -1.
int FirstInkFreePage(Book *book, int from) {
  for (int i = from; i < (int)book->GetPageCount(); ++i) {
    int v[2];
    CountVisibleByScreen(book->GetPage(i), v);
    if (v[0] == 0 && v[1] == 0) return i;
  }
  return -1;
}

void TestRealEpubOpenFromEnv() {
  const char *real_epub = getenv("REAL_EPUB_PATH");
  if (!real_epub || real_epub[0] == '\0') {
    fprintf(stderr, "SKIP TestRealEpubOpenFromEnv: REAL_EPUB_PATH not set\n");
    return;
  }

  FILE *fp = fopen(real_epub, "r");
  if (!fp)
    Fail("real epub open: fixture exists", "REAL_EPUB_PATH cannot be opened");
  fclose(fp);

  std::string path(real_epub);
  size_t slash = path.find_last_of('/');
  std::string folder = slash == std::string::npos ? "." : path.substr(0, slash);
  std::string filename =
      slash == std::string::npos ? path : path.substr(slash + 1);

  Book *book = MakeEpubBook(folder.c_str(), filename.c_str());
  uint8_t err = EpubOpen(book);
  ExpectFalse("real epub open: no error", err != 0);
  ExpectGt("real epub open: pages > 0", (int)book->GetPageCount(), 0);
  ExpectTrue("real epub open: stops before unsafe 3DS page volume",
             book->GetPageCount() <= 5500);
  // Forced breaks (spine boundary, page-break-before/after, covers) must not
  // leave pages without ink.
  const int blank = FirstInkFreePage(book, 0);
  ExpectTrue("real epub open: no blank page", blank < 0);

  book->Close();
  delete book;
}

// Gutenberg-style chapter openers stack a spine boundary, div.chapter
// page-break-before and h2 page-break-before; they must collapse into one
// page start instead of leaving pages with no visible content.
void TestRedundantForcedBreaksLeaveNoBlankPage() {
  Book *book = MakeEpubBook(TEST_FIXTURES_DIR "/books", "chapter-breaks.epub");
  ExpectFalse("chapter breaks EPUB opens", EpubOpen(book) != 0);
  ExpectGt("chapter breaks EPUB has pages", (int)book->GetPageCount(), 2);
  const int blank = FirstInkFreePage(book, 0);
  if (blank >= 0) {
    char buf[64];
    snprintf(buf, sizeof(buf), "page %d has no visible content", blank);
    Fail("chapter breaks: no blank page", buf);
  }
  // Each chapter still starts its own page.
  int starts = 0;
  for (int i = 0; i < (int)book->GetPageCount(); ++i) {
    Page *pg = book->GetPage(i);
    std::string t;
    for (int j = 0; j < pg->GetLength(); ++j)
      if (pg->GetBuffer()[j] < 0x80) t += (char)pg->GetBuffer()[j];
    if (t.find("Chapter") != std::string::npos) ++starts;
  }
  ExpectTrue("chapter breaks: three chapter pages", starts == 3);
  book->Close();
  delete book;
}

// Calibre/InDesign chapters often end with an unclosed centred <p> before
// </body>. Expat stops before end("body"), and the recovery flush must not
// turn the style markers left after a full cover page into a page.
void TestUnclosedChapterTailLeavesNoBlankPage() {
  InlineImageMetadata meta{750, 1000, true};
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_PAGE;
  plan.draw_width = 216;
  plan.draw_height = 288;
  plan.consume_rest_of_screen = true;
  // The body margin keeps the pen off the screen start, so the real planner
  // moves the cover to the bottom screen and the page is full afterwards.
  plan.advance_before = true;
  plan.page_breaks = 1;
  plan.next_text_screen = 0;
  ConfigureBookInlineImageStub(meta, plan, true);
  Book *book = MakeEpubBook(TEST_FIXTURES_DIR "/books", "unclosed-tail.epub");
  ExpectFalse("unclosed tail EPUB opens", EpubOpen(book) != 0);
  ResetBookInlineImageStubState();
  ExpectGt("unclosed tail EPUB has pages", (int)book->GetPageCount(), 1);
  const int blank = FirstInkFreePage(book, 0);
  if (blank >= 0) {
    char buf[64];
    snprintf(buf, sizeof(buf), "page %d has no visible content", blank);
    Fail("unclosed tail: no blank page", buf);
  }
  book->Close();
  delete book;
}

// #198: a document ending mid first screen followed by a plate used to leave
// the second screen blank and put the plate on the next spread.
std::string PageAscii(Page *pg) {
  std::string t;
  for (int j = 0; j < pg->GetLength(); ++j)
    if (pg->GetBuffer()[j] < 0x80 && pg->GetBuffer()[j] > 0x20)
      t += (char)pg->GetBuffer()[j];
  return t;
}

void TestPlateAfterShortDocumentTakesFreeScreen() {
  InlineImageMetadata meta{600, 900, true};
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_PAGE;
  plan.draw_width = 216;
  plan.draw_height = 288;
  plan.consume_rest_of_screen = true;
  plan.next_text_screen = 0;
  ConfigureBookInlineImageStub(meta, plan, true);
  Book *book = MakeEpubBook(TEST_FIXTURES_DIR "/books", "spread-break.epub");
  ExpectFalse("spread break EPUB opens", EpubOpen(book) != 0);
  ResetBookInlineImageStubState();
  ExpectTrue("spread break: seven pages", book->GetPageCount() == 7);
  const char *expect[7] = {"ONE", "TWO", "THREE", "FOURA", "FOURB", "FIVE", "SIX"};
  int v[2];
  // d1 + plate share page 0: text on screen 0, plate on screen 1.
  CountVisibleByScreen(book->GetPage(0), v);
  ExpectTrue("plate after short document: text above, plate below",
             v[0] > 0 && v[1] == 1);
  ExpectTrue("page 0 holds ONE", PageAscii(book->GetPage(0)).find("ONE") != std::string::npos);
  // d2 text, d3 text: each opens its own page.
  ExpectTrue("page 1 is TWO", PageAscii(book->GetPage(1)).find("TWO") != std::string::npos);
  ExpectTrue("page 2 is THREE", PageAscii(book->GetPage(2)).find("THREE") != std::string::npos);
  // page-break-before plate inside a document takes the free screen too.
  CountVisibleByScreen(book->GetPage(3), v);
  ExpectTrue("page-break-before plate: text above, plate below",
             v[0] > 0 && v[1] == 1);
  ExpectTrue("page 3 holds FOURA", PageAscii(book->GetPage(3)).find("FOURA") != std::string::npos);
  // page-break-before before text still starts a new page.
  ExpectTrue("page 5 is FIVE", PageAscii(book->GetPage(5)).find("FIVE") != std::string::npos);
  ExpectTrue("page 5 does not hold SIX", PageAscii(book->GetPage(5)).find("SIX") == std::string::npos);
  // The page pending at the end of the book is not lost.
  ExpectTrue("last page SIX is flushed", PageAscii(book->GetPage(6)).find("SIX") != std::string::npos);
  for (int i = 1; i < 7; ++i) {
    if (i == 3) continue;
    ExpectTrue(expect[i], PageAscii(book->GetPage(i)).find(expect[i]) != std::string::npos);
  }
  // Document start pages follow where each document's first content landed.
  const auto &starts = book->GetChapterDocStartPages();
  const char *keys[5] = {"OEBPS/d1.xhtml", "OEBPS/d2.xhtml", "OEBPS/d3.xhtml",
                         "OEBPS/d4.xhtml", "OEBPS/d5.xhtml"};
  const int want[5] = {0, 0, 2, 3, 5};
  for (int i = 0; i < 5; ++i) {
    auto it = starts.find(keys[i]);
    ExpectTrue(keys[i], it != starts.end());
    if (it != starts.end() && it->second != want[i]) {
      char buf[96];
      snprintf(buf, sizeof(buf), "doc start %d expected page %d, got %d", i + 1,
               want[i], (int)it->second);
      Fail("doc start pages", buf);
    }
  }
  book->Close();
  delete book;
}

// A band-sized plate (narrower than a page) after a document that ends on the
// first screen also takes the free second screen; the text after it follows
// on that screen.
void TestBandPlateAfterShortDocumentTakesFreeScreen() {
  InlineImageMetadata meta{600, 300, true};
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  plan.draw_width = 216;
  plan.draw_height = 108;
  plan.consume_rest_of_screen = false;
  plan.next_text_screen = 1;
  ConfigureBookInlineImageStub(meta, plan, true);
  Book *book = MakeEpubBook(TEST_FIXTURES_DIR "/books", "spread-break.epub");
  ExpectFalse("band spread break EPUB opens", EpubOpen(book) != 0);
  ResetBookInlineImageStubState();
  int v[2];
  CountVisibleByScreen(book->GetPage(0), v);
  ExpectTrue("band plate: text above, plate below", v[0] > 0 && v[1] >= 1);
  ExpectTrue("band page 0 holds ONE",
             PageAscii(book->GetPage(0)).find("ONE") != std::string::npos);
  ExpectTrue("band page 0 holds TWO after the plate",
             PageAscii(book->GetPage(0)).find("TWO") != std::string::npos);
  ExpectTrue("band: five pages", book->GetPageCount() == 5);
  ExpectTrue("band page 1 is THREE",
             PageAscii(book->GetPage(1)).find("THREE") != std::string::npos);
  const auto &starts = book->GetChapterDocStartPages();
  auto it = starts.find("OEBPS/d2.xhtml");
  ExpectTrue("band: d2 starts on the carried page",
             it != starts.end() && it->second == 0);
  book->Close();
  delete book;
}

// A chapter listed in the table of contents always starts on a new page: the
// plate that opens it must not move onto the free screen of the page before.
// Documents outside the table of contents keep merging, and anchors met while a
// page is held resolve to the page their content really lands on.
// A Calibre split opens with <span><br clear="all"/></span>. The blank line it
// leaves on an otherwise empty screen must not push the opening plate to the
// second screen.
void TestLeadingBlankLineDoesNotPushPlate() {
  InlineImageMetadata meta{700, 576, true};
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_PAGE;
  plan.draw_width = 216;
  plan.draw_height = 288;
  plan.consume_rest_of_screen = true;
  plan.next_text_screen = 1;
  ConfigureBookInlineImageStub(meta, plan, true);
  Book *book = MakeEpubBook(TEST_FIXTURES_DIR "/books", "leading-break.epub");
  Text *ts = book->GetText();
  ConfigureBookInlineImageStubAdvanceUnlessAtTop(
      true, ts->margin.left, ts->margin.top + ts->GetHeight());
  ExpectFalse("leading break EPUB opens", EpubOpen(book) != 0);
  ResetBookInlineImageStubState();
  int v[2];
  CountVisibleByScreen(book->GetPage(0), v);
  ExpectTrue("leading break: plate on the first screen", v[0] == 1);
  ExpectTrue("leading break: text after the plate on the second screen",
             v[1] > 0);
  ExpectTrue("leading break: one page", book->GetPageCount() == 1);
  book->Close();
  delete book;
}

void TestTocChapterStartsOnNewPage() {
  InlineImageMetadata meta{600, 300, true};
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_BAND;
  plan.draw_width = 216;
  plan.draw_height = 108;
  plan.consume_rest_of_screen = false;
  plan.next_text_screen = 1;
  ConfigureBookInlineImageStub(meta, plan, true);
  Book *book = MakeEpubBook(TEST_FIXTURES_DIR "/books", "spread-toc.epub");
  ExpectFalse("spread toc EPUB opens", EpubOpen(book) != 0);
  ResetBookInlineImageStubState();
  ExpectTrue("spread toc: seven pages", book->GetPageCount() == 7);
  int v[2];
  // t2 is not a chapter: its plate shares page 0 with ONE.
  CountVisibleByScreen(book->GetPage(0), v);
  ExpectTrue("toc: non-chapter plate merges below ONE", v[0] > 0 && v[1] >= 1);
  ExpectTrue("toc: page 0 holds TWO",
             PageAscii(book->GetPage(0)).find("TWO") != std::string::npos);
  // t4 is a chapter: THREE keeps a free second screen, FOUR opens page 2.
  CountVisibleByScreen(book->GetPage(1), v);
  ExpectTrue("toc: THREE page has an empty second screen", v[0] > 0 && v[1] == 0);
  ExpectTrue("toc: page 2 holds FOUR",
             PageAscii(book->GetPage(2)).find("FOUR") != std::string::npos);
  // t7#ch is a chapter: SIX keeps its second screen, the plate opens page 5.
  CountVisibleByScreen(book->GetPage(4), v);
  ExpectTrue("toc: SIX page has an empty second screen", v[0] > 0 && v[1] == 0);
  ExpectTrue("toc: page 5 holds SEVEN",
             PageAscii(book->GetPage(5)).find("SEVEN") != std::string::npos);
  // t9 is not a chapter: its plate merges onto EIGHT's page.
  CountVisibleByScreen(book->GetPage(6), v);
  ExpectTrue("toc: non-chapter pbb plate merges below EIGHT", v[0] > 0 && v[1] >= 1);

  const auto &starts = book->GetChapterDocStartPages();
  const char *keys[4] = {"OEBPS/t3.xhtml", "OEBPS/t4.xhtml", "OEBPS/t6.xhtml",
                         "OEBPS/t7.xhtml"};
  const int want[4] = {1, 2, 4, 5};
  for (int i = 0; i < 4; ++i) {
    auto it = starts.find(keys[i]);
    ExpectTrue(keys[i], it != starts.end());
    if (it != starts.end() && it->second != want[i]) {
      char buf[96];
      snprintf(buf, sizeof(buf), "%s expected page %d, got %d", keys[i],
               want[i], (int)it->second);
      Fail("toc doc start pages", buf);
    }
  }
  // Resolved table of contents: One 0, Three 1, Four 2, Seven (fragment) 5.
  const int chapter_page[4] = {0, 1, 2, 5};
  const auto &chapters = book->GetChapters();
  ExpectTrue("toc: four chapters", chapters.size() == 4);
  for (size_t i = 0; i < chapters.size() && i < 4; ++i) {
    if (chapters[i].page != chapter_page[i]) {
      char buf[96];
      snprintf(buf, sizeof(buf), "chapter %d expected page %d, got %d", (int)i,
               chapter_page[i], (int)chapters[i].page);
      Fail("toc chapter pages", buf);
    }
  }
  // Anchors: before a merged plate -> the held page; before text that follows
  // a held page -> the page after it.
  struct { const char *href; int page; } anchors[4] = {
      {"OEBPS/t2.xhtml#merged", 0},
      {"OEBPS/t6.xhtml#plain", 4},
      {"OEBPS/t7.xhtml#ch", 5},
      {"OEBPS/t9.xhtml#again", 6}};
  for (int i = 0; i < 4; ++i) {
    u16 page = 0;
    ExpectTrue(anchors[i].href, book->FindChapterAnchorPage(anchors[i].href, &page));
    if (page != anchors[i].page) {
      char buf[96];
      snprintf(buf, sizeof(buf), "%s expected page %d, got %d", anchors[i].href,
               anchors[i].page, (int)page);
      Fail("toc anchor pages", buf);
    }
  }
  book->Close();
  delete book;
}

// A full-page SVG cover with page-break-after, followed by another spine item,
// must yield exactly the cover page and the text page, with no empty page
// between them (the </body> flush used to append the empty remainder).
void TestCoverPageIsNotFollowedByBlankPage() {
  InlineImageMetadata meta{750, 1000, true};
  InlineImageLayoutPlan plan{};
  plan.mode = INLINE_IMAGE_LAYOUT_PAGE;
  plan.draw_width = 216;
  plan.draw_height = 288;
  plan.consume_rest_of_screen = true;
  plan.next_text_screen = 1;
  ConfigureBookInlineImageStub(meta, plan, true);
  Book *book = MakeEpubBook(TEST_FIXTURES_DIR "/books", "cover-page.epub");
  ExpectFalse("cover page EPUB opens", EpubOpen(book) != 0);
  ResetBookInlineImageStubState();
  const int blank = FirstInkFreePage(book, 0);
  if (blank >= 0) {
    char buf[64];
    snprintf(buf, sizeof(buf), "page %d has no visible content", blank);
    Fail("cover page: no blank page", buf);
  }
  ExpectTrue("cover page: cover then text", book->GetPageCount() == 2);
  int v[2];
  CountVisibleByScreen(book->GetPage(0), v);
  ExpectTrue("cover page: image on first screen", v[0] == 1 && v[1] == 0);
  book->Close();
  delete book;
}

// Index helper: PrepareForOpen + epub_parser::Index (metadata-only path).
uint8_t EpubIndex(Book *book) {
  book->PrepareForOpen();
  std::string path = std::string(book->GetFolderName()) + "/" +
                     std::string(book->GetFileName());
  return epub_parser::Index(book, path);
}

void TestEpubIndexMetadata() {
  const char *fixture = TEST_FIXTURES_DIR "/books/basic.epub";
  FILE *fp = fopen(fixture, "r");
  if (!fp)
    Fail("required EPUB fixture", "cannot open repository fixture");
  fclose(fp);

  Book *book = MakeEpubBook(TEST_FIXTURES_DIR "/books", "basic.epub");
  uint8_t err = EpubIndex(book);
  ExpectFalse("epub index: no error", err != 0);

  const char *title = book->GetTitle();
  ExpectTrue("epub index: title set", title != nullptr && title[0] != '\0');
  ExpectTrue("epub index: title matches",
             title != nullptr && std::string(title) == "Basic EPUB Fixture");

  const std::string &author = book->GetAuthor();
  ExpectTrue("epub index: author set", !author.empty());
  ExpectTrue("epub index: author matches", author == "3dslibris Test");

  book->Close();
  ExpectTrue("close releases parsed pages", book->GetPageCount() == 0);
  delete book;
}

void TestEpubIndexMissingFile() {
  Book *book = MakeEpubBook("/tmp", "nonexistent_3dslibris_epub.epub");
  uint8_t err = EpubIndex(book);
  ExpectTrue("epub index missing: returns error", err != 0);
  book->Close();
  delete book;
}

void TestEpubIndexThenOpen() {
  const char *fixture = TEST_FIXTURES_DIR "/books/basic.epub";
  FILE *fp = fopen(fixture, "r");
  if (!fp)
    Fail("required EPUB fixture", "cannot open repository fixture");
  fclose(fp);

  Book *book = MakeEpubBook(TEST_FIXTURES_DIR "/books", "basic.epub");

  uint8_t err_idx = EpubIndex(book);
  ExpectFalse("epub index-then-open: index no error", err_idx != 0);

  const char *title_after_index = book->GetTitle();
  ExpectTrue("epub index-then-open: title set after index",
             title_after_index != nullptr && title_after_index[0] != '\0');

  book->Close();

  uint8_t err_open = EpubOpen(book);
  ExpectFalse("epub index-then-open: open no error", err_open != 0);
  ExpectGt("epub index-then-open: pages > 0", (int)book->GetPageCount(), 0);

  book->Close();
  ExpectTrue("close releases parsed pages", book->GetPageCount() == 0);
  delete book;
}

// ---------------------------------------------------------------------------
// Cache layout params matching the Text stub fixed metrics.
// ---------------------------------------------------------------------------

static const char *kCacheBookPath = "/tmp/3dslibris_cache_roundtrip_book.epub";
static const int   kCachePx       = 14;
static const int   kCacheLS       = 2;
static const int   kCachePS       = 0;
static const int   kCachePI       = 0;
static const int   kCacheOri      = 0;
static const int   kCacheMl       = 12;
static const int   kCacheMr       = 12;
static const int   kCacheMt       = 10;
static const int   kCacheMb       = 36;

// Discover the file the serializer actually wrote. Recomputing a hash here
// previously let obsolete cache keys make every corruption case miss the file.
static std::string CacheFilePath(const char *cache_dir) {
  DIR *dir = opendir(cache_dir);
  ExpectTrue("cache output directory exists", dir != nullptr);
  std::string path;
  while (dirent *entry = readdir(dir)) {
    const std::string name(entry->d_name);
    if (name.size() >= 4 && name.substr(name.size() - 4) == ".epc") {
      ExpectTrue("only one cache artifact", path.empty());
      path = std::string(cache_dir) + "/" + name;
    }
  }
  closedir(dir);
  ExpectTrue("serializer created cache artifact", !path.empty());
  return path;
}

static void InvokeSave(Book *book, const char *path) {
  epub_page_cache::Save(book, path,
                        kCachePx, kCacheLS, kCachePS, kCachePI, kCacheOri,
                        kCacheMl, kCacheMr, kCacheMt, kCacheMb,
                        nullptr, false);
}

static bool InvokeTryLoad(Book *book, const char *path) {
  return epub_page_cache::TryLoad(book, path,
                                  kCachePx, kCacheLS, kCachePS, kCachePI, kCacheOri,
                                  kCacheMl, kCacheMr, kCacheMt, kCacheMb,
                                  nullptr);
}

// ---------------------------------------------------------------------------
// Roundtrip test
// ---------------------------------------------------------------------------

void TestEpubPageCacheRoundtrip() {
  char cache_dir[] = "/tmp/3dslibris-cache-rt-XXXXXX";
  ExpectTrue("cache roundtrip directory", mkdtemp(cache_dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(cache_dir);

  // Build a Book with 2 pages, 1 chapter, a title, and an inline link href.
  Book *book = MakeEpubBook("/tmp", "3dslibris_cache_roundtrip_book.epub");
  book->SetTitle("Cache Roundtrip Title");
  book->AppendPage();   // page 0 (empty buffer)
  Page *linked_page = book->AppendPage();
  const u16 href_id = book->RegisterInlineLinkHref("OEBPS/ch1.xhtml#section");
  const uint32_t linked_buffer[] = {TEXT_LINK_START, href_id, 'G',
                                    'o', TEXT_LINK_END};
  linked_page->SetBuffer(linked_buffer,
                         (int)(sizeof(linked_buffer) / sizeof(linked_buffer[0])));
  book->AddChapter(0, "Cache Chapter One", 0);
  book->SetChapterAnchorPage("OEBPS/ch1.xhtml#section", 1);

  InvokeSave(book, kCacheBookPath);

  // Load into a fresh Book.
  Book *book2 = MakeEpubBook("/tmp", "3dslibris_cache_roundtrip_book.epub");
  bool loaded = InvokeTryLoad(book2, kCacheBookPath);

  ExpectTrue("cache roundtrip: TryLoad returns true", loaded);
  ExpectTrue("cache roundtrip: page count matches",
             (int)book2->GetPageCount() == (int)book->GetPageCount());
  const char *t = book2->GetTitle();
  ExpectTrue("cache roundtrip: title survives",
             t && std::string(t) == "Cache Roundtrip Title");
  ExpectTrue("cache roundtrip: chapter count matches",
             book2->GetChapters().size() == 1);
  if (!book2->GetChapters().empty())
    ExpectTrue("cache roundtrip: chapter title survives",
               book2->GetChapters()[0].title == "Cache Chapter One");
  ExpectTrue("cache roundtrip: inline href count survives",
             book2->GetInlineLinkHrefCount() == 1);
  const std::string *href = book2->GetInlineLinkHref(1);
  ExpectTrue("cache roundtrip: inline href survives",
             href && *href == "OEBPS/ch1.xhtml#section");
  Page *loaded_linked_page = book2->GetPage(1);
  ExpectTrue("cache roundtrip: link token page survives",
             loaded_linked_page && loaded_linked_page->GetSelectableCount() == 1);
  u16 anchor_page = 0;
  ExpectTrue("cache roundtrip: inline anchor target survives",
             book2->FindChapterAnchorPage("OEBPS/ch1.xhtml#section",
                                          &anchor_page) &&
                 anchor_page == 1);

  book->Close();
  book2->Close();
  delete book;
  delete book2;

  // Cleanup
  epub_page_cache::SetCacheDirForTest(nullptr);
  std::string cache_file = CacheFilePath(cache_dir);
  if (!cache_file.empty())
    remove(cache_file.c_str());
  rmdir(cache_dir);
  ExpectTrue("cache directory removed", access(cache_dir, F_OK) != 0);
}

// ---------------------------------------------------------------------------
// Header validation tests (using the same temp dir trick)
// ---------------------------------------------------------------------------

static std::vector<unsigned char> ReadBytes(const std::string &path) {
  FILE *fp = fopen(path.c_str(), "rb");
  ExpectTrue("read cache artifact", fp != nullptr);
  std::vector<unsigned char> bytes;
  unsigned char buffer[256];
  size_t n;
  while ((n = fread(buffer, 1, sizeof(buffer), fp)) > 0)
    bytes.insert(bytes.end(), buffer, buffer + n);
  ExpectTrue("cache artifact read completes", !ferror(fp));
  fclose(fp);
  return bytes;
}

static void WriteBytes(const std::string &path,
                       const std::vector<unsigned char> &bytes) {
  FILE *fp = fopen(path.c_str(), "wb");
  ExpectTrue("write cache artifact", fp != nullptr);
  ExpectTrue("complete cache write", fwrite(bytes.data(), 1, bytes.size(), fp) == bytes.size());
  ExpectTrue("cache write closes", fclose(fp) == 0);
}

void TestEpubPageCacheHeaderValidation() {
  char cache_dir[] = "/tmp/3dslibris-cache-hv-XXXXXX";
  ExpectTrue("cache validation directory", mkdtemp(cache_dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(cache_dir);
  Book *source = MakeEpubBook("/tmp", "3dslibris_cache_roundtrip_book.epub");
  source->SetTitle("Cache validation");
  const uint32_t text[] = {'A', 'B', 'C'};
  source->AppendPage()->SetBuffer(text, 3);
  source->AddChapter(0, "Persisted chapter", 0);
  source->SetChapterAnchorPage("OEBPS/ch1.xhtml#target", 0);
  source->RegisterInlineLinkHref("OEBPS/ch1.xhtml#target");
  InvokeSave(source, kCacheBookPath);
  const std::string path = CacheFilePath(cache_dir);
  const std::vector<unsigned char> valid = ReadBytes(path);
  ExpectGt("cache includes body after current header", (int)valid.size(), 32);
  Book *loaded = MakeEpubBook("/tmp", "3dslibris_cache_roundtrip_book.epub");
  ExpectTrue("uncorrupted Save output loads before mutations", InvokeTryLoad(loaded, kCacheBookPath));
  ExpectTrue("positive control has real text", loaded->GetPage(0)->GetLength() == 3 &&
             loaded->GetPage(0)->GetBuffer()[1] == 'B');
  loaded->Close();

  // Byte offsets are the on-disk field contract. Every mutation preserves
  // the valid version and body except for the single field under test.
  struct Mutation { size_t offset; size_t size; uint32_t value; };
  const Mutation mutations[] = {
      {0, 4, 0xDEADBEEF}, {4, 2, 0xFFFF}, {6, 2, 1001},
      {8, 4, 0}, {8, 4, 50001}, {12, 4, 4001}, {16, 4, 4001},
      {20, 4, 8193}, {24, 4, 65536}, {28, 4, 65536}};
  for (const Mutation &mutation : mutations) {
    std::vector<unsigned char> corrupt = valid;
    for (size_t i = 0; i < mutation.size; ++i)
      corrupt[mutation.offset + i] = (unsigned char)(mutation.value >> (8 * i));
    WriteBytes(path, corrupt);
    ExpectFalse("reject mutated cache header", InvokeTryLoad(loaded, kCacheBookPath));
    ExpectTrue("invalid cache is evicted", access(path.c_str(), F_OK) != 0);
    ExpectTrue("invalid header cannot expose partial pages", loaded->GetPageCount() == 0);
    loaded->Close();
  }
  const size_t lengths[] = {4, 32, valid.size() - 1};
  for (size_t length : lengths) {
    WriteBytes(path, std::vector<unsigned char>(valid.begin(), valid.begin() + length));
    ExpectFalse("reject truncated actual cache", InvokeTryLoad(loaded, kCacheBookPath));
    ExpectTrue("truncated cache is evicted", access(path.c_str(), F_OK) != 0);
    ExpectTrue("truncated body clears partially decoded pages", loaded->GetPageCount() == 0);
    ExpectTrue("truncated body clears partially decoded chapters", loaded->GetChapters().empty());
    ExpectTrue("truncated body clears link registry", loaded->GetInlineLinkHrefCount() == 0);
    loaded->Close();
  }
  WriteBytes(path, valid);
  ExpectTrue("restored original cache loads after negative controls", InvokeTryLoad(loaded, kCacheBookPath));
  ExpectTrue("restored title survives", std::string(loaded->GetTitle()) == "Cache validation");
  source->Close();
  loaded->Close();
  delete source;
  delete loaded;
  epub_page_cache::SetCacheDirForTest(nullptr);
  ExpectTrue("remove cache artifact", remove(path.c_str()) == 0);
  ExpectTrue("remove cache directory", rmdir(cache_dir) == 0);
}

void TestEpubStreamCommitAndAbort() {
  char cache_dir[] = "/tmp/3dslibris-cache-stream-XXXXXX";
  ExpectTrue("stream cache directory", mkdtemp(cache_dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(cache_dir);
  Book *source = MakeEpubBook("/tmp", "3dslibris_cache_roundtrip_book.epub");
  const uint32_t first[] = {'F', 'i', 'r', 's', 't'};
  const uint32_t second[] = {'L', 'a', 's', 't'};
  source->AppendPage()->SetBuffer(first, 5);
  page_search::Events search_events;
  page_search::Annotate(search_events, 2, page_search::Skip);
  source->GetPage(0)->SetSearchEvents(search_events);
  epub_page_cache::StreamWriter writer;
  ExpectTrue("stream begin", writer.Begin(source, kCacheBookPath,
      kCachePx, kCacheLS, kCachePS, kCachePI, kCacheOri,
      kCacheMl, kCacheMr, kCacheMt, kCacheMb, nullptr));
  ExpectTrue("stream first batch", writer.FlushPages(source, 0));
  writer.Abort();
  writer.Abort();
  ExpectFalse("aborted stream closed", writer.IsOpen());
  DIR *aborted_dir = opendir(cache_dir);
  ExpectTrue("inspect aborted stream directory", aborted_dir != nullptr);
  unsigned artifacts = 0;
  while (dirent *entry = readdir(aborted_dir))
    if (entry->d_name[0] != '.')
      ++artifacts;
  closedir(aborted_dir);
  ExpectTrue("aborted stream removes every partial artifact", artifacts == 0);
  Book *loaded = MakeEpubBook("/tmp", "3dslibris_cache_roundtrip_book.epub");
  ExpectFalse("aborted stream cannot be loaded", InvokeTryLoad(loaded, kCacheBookPath));
  ExpectTrue("restart stream", writer.Begin(source, kCacheBookPath,
      kCachePx, kCacheLS, kCachePS, kCachePI, kCacheOri,
      kCacheMl, kCacheMr, kCacheMt, kCacheMb, nullptr));
  ExpectTrue("stream first page", writer.FlushPages(source, 0));
  source->AppendPage()->SetBuffer(second, 4);
  source->AddChapter(1, "Second streamed page", 1);
  ExpectTrue("stream incremental second page", writer.FlushPages(source, 1));
  ExpectTrue("commit stream", writer.Finalize(source));
  const std::string path = CacheFilePath(cache_dir);
  ExpectFalse("committed stream closed", writer.IsOpen());
  ExpectTrue("committed stream loads", InvokeTryLoad(loaded, kCacheBookPath));
  ExpectTrue("stream pages not duplicated", loaded->GetPageCount() == 2);
  ExpectTrue("stream preserves search metadata", loaded->GetPage(0)->GetSearchEvents() == search_events);
  ExpectTrue("first stream page content", loaded->GetPage(0)->GetLength() == 5 && loaded->GetPage(0)->GetBuffer()[0] == 'F');
  ExpectTrue("second stream page content", loaded->GetPage(1)->GetLength() == 4 && loaded->GetPage(1)->GetBuffer()[0] == 'L');
  ExpectTrue("stream chapter target", loaded->GetChapters().size() == 1 && loaded->GetChapters()[0].page == 1);
  source->Close(); loaded->Close();
  delete source; delete loaded;
  epub_page_cache::SetCacheDirForTest(nullptr);
  ExpectTrue("remove committed stream", remove(path.c_str()) == 0);
  ExpectTrue("remove stream directory", rmdir(cache_dir) == 0);
}

void TestNavSpineOrderAndAnchors() {
  const char *fixture = getenv("TEST_EPUB_NAV_PATH");
  ExpectTrue("NAV fixture supplied", fixture != nullptr);
  const std::string path(fixture);
  const size_t slash = path.find_last_of('/');
  Book *book = MakeEpubBook(path.substr(0, slash).c_str(), path.substr(slash + 1).c_str());
  ExpectFalse("packaged NAV EPUB opens", EpubOpen(book) != 0);
  const char *labels[] = {"First navigation label", "Second navigation label", "Final navigation label"};
  const char *hrefs[] = {"OEBPS/chapter1.xhtml#start", "OEBPS/chapter1.xhtml#later", "OEBPS/chapter2.xhtml#final"};
  const std::vector<ChapterEntry> &chapters = book->GetChapters();
  ExpectTrue("all metadata NAV entries retained", chapters.size() == 3);
  for (size_t i = 0; i < 3; ++i) {
    ExpectTrue("NAV metadata labels replace document titles", chapters[i].title == labels[i]);
    u16 anchor_page = 65535;
    ExpectTrue("NAV target resolves actual parsed anchor", book->FindChapterAnchorPage(hrefs[i], &anchor_page));
    ExpectTrue("chapter points to its own fragment", chapters[i].page == anchor_page);
    if (i > 0)
      ExpectTrue("NAV follows spine and distinct within-document anchors", chapters[i].page > chapters[i-1].page);
  }
  book->Close();
  delete book;
}

void TestMissingNavFallsBackToNcxAcrossCache() {
  const char *fixture = getenv("TEST_EPUB_NCX_FALLBACK_PATH");
  ExpectTrue("NCX fallback fixture supplied", fixture != nullptr);
  const std::string path(fixture);
  const size_t slash = path.find_last_of('/');
  const char *tmp_root = getenv("TMPDIR");
  std::string dir_template = std::string(tmp_root && *tmp_root ? tmp_root : "/tmp") + "/3dslibris-ncx-fallback-XXXXXX";
  std::vector<char> dir_buf(dir_template.begin(), dir_template.end());
  dir_buf.push_back('\0');
  // Fail() exits immediately, so a failed run intentionally leaves this temp
  // directory behind for inspection; it is removed only on success.
  char *dir = dir_buf.data();
  ExpectTrue("NCX fallback cache directory", mkdtemp(dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(dir);
  epub_relayout_memo::Clear();
  Book *book = MakeEpubBook(path.substr(0, slash).c_str(), path.substr(slash + 1).c_str());
  const char *labels[] = {"NCX first", "NCX later", "NCX final"};
  const char *hrefs[] = {"OEBPS/chapter1.xhtml#start", "OEBPS/chapter1.xhtml#later", "OEBPS/chapter2.xhtml#final"};
  const char *headings[] = {"Body heading A", "Body heading B", "Body heading C"};
  u16 cold_pages[3] = {0, 0, 0};
  epub_parser::Preparation prep;
  for (int run = 0; run < 2; ++run) {
    ExpectTrue("NCX fallback preparation begins", prep.Begin(book, path));
    bool saved_pages = false;
    while (prep.Step() == epub_parser::Preparation::Pending)
      saved_pages |= std::string(prep.Label()) == "saving cache... B: cancel";
    ExpectTrue("NCX fallback preparation completes",
               prep.GetResult() == epub_parser::Preparation::Complete && !prep.PersistenceFailed());
    if (run == 0) ExpectTrue("cold open saves pages", saved_pages);
    else ExpectFalse("warm open reuses cached pages", saved_pages);
    const auto &chapters = book->GetChapters();
    ExpectTrue("NCX fallback retains all entries", chapters.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
      u16 anchor_page = 65535;
      ExpectTrue("NCX metadata label survives", chapters[i].title == labels[i]);
      ExpectTrue("NCX fragment resolves", book->FindChapterAnchorPage(hrefs[i], &anchor_page));
      ExpectTrue("NCX entry points to its fragment", chapters[i].page == anchor_page);
      bool found_heading = false;
      for (const auto &line : page_text_extract_utils::ExtractTextLinesFromPage(book->GetPage(chapters[i].page)))
        found_heading |= line.find(headings[i]) != std::string::npos;
      ExpectTrue("NCX target contains the expected heading", found_heading);
      if (run == 0) cold_pages[i] = chapters[i].page;
      else ExpectTrue("cached NCX target matches cold open", chapters[i].page == cold_pages[i]);
      if (i > 0) ExpectTrue("NCX targets are distinct and ordered", chapters[i].page > chapters[i - 1].page);
    }
    book->Close();
    if (run == 0) {
      ExpectTrue("cold run published cache", access(CacheFilePath(dir).c_str(), F_OK) == 0);
      epub_relayout_memo::Clear();
    }
  }
  delete book;
  const std::string cache_file = CacheFilePath(dir);
  epub_page_cache::SetCacheDirForTest(nullptr);
  epub_relayout_memo::Clear();
  ExpectTrue("remove NCX fallback cache", remove(cache_file.c_str()) == 0);
  ExpectTrue("remove NCX fallback directory", rmdir(dir) == 0);
}

void TestDeferredTocProxyTargets() {
  const char *fixture = getenv("TEST_EPUB_PROXY_PATH");
  ExpectTrue("proxy fixture supplied", fixture != nullptr);
  const std::string path(fixture);
  const size_t slash = path.find_last_of('/');
  Book *book = MakeEpubBook(path.substr(0, slash).c_str(), path.substr(slash + 1).c_str());
  ExpectTrue("proxy EPUB parses actual content", EpubOpen(book) == 0);
  auto page_with_text = [book](const char *text) -> u16 {
    for (int i = 0; i < book->GetPageCount(); ++i)
      for (const auto &line : page_text_extract_utils::ExtractTextLinesFromPage(book->GetPage(i)))
        if (line.find(text) != std::string::npos) return (u16)i;
    Fail(text, "fixture text not found in actual pages");
  };
  const u16 first = page_with_text("Body heading A");
  const u16 deep = page_with_text("Body heading B");
  const u16 second = page_with_text("Body heading C");
  ExpectTrue("anchor target differs from both document starts", first < deep && deep < second);
  std::vector<std::vector<u32>> pages;
  for (int i = 0; i < book->GetPageCount(); ++i) {
    Page *page = book->GetPage(i);
    pages.emplace_back();
    if (page->GetLength() > 0)
      pages.back().assign(page->GetBuffer(), page->GetBuffer() + page->GetLength());
  }
  // Exercise deferred recovery with incomplete anchors but intact document
  // starts and parsed headings. No parser or ZIP lookup is mocked.
  book->ClearChapterAnchors();
  book->SetChapterAnchorPage("OEBPS/chapter1.xhtml#later", deep);
  book->ClearChapters();
  book->AddChapter(first, "Body heading A");
  book->AddChapter(deep, "Body heading B");
  book->AddChapter(second, "Body heading C");
  const char *titles[] = {"Proxy anchor label", "Proxy document label", "Proxy fragment label"};
  const u16 targets[] = {deep, second, first};
  book->SetTocConfidence(TOC_QUALITY_UNKNOWN, 0, 0, 0);
  for (int run = 0; run < 2; ++run) {
    ExpectTrue("deferred proxy resolution succeeds", epub_parser::ResolveToc(book, path) == 0);
    const auto &chapters = book->GetChapters();
    ExpectTrue("unmatched index proxy is excluded", chapters.size() == 3);
    ExpectTrue("the quality is known without a log",
               book->GetTocQuality() != TOC_QUALITY_UNKNOWN);
    for (size_t i = 0; i < 3; ++i) {
      ExpectTrue("proxy preserves NAV label and order", chapters[i].title == titles[i]);
      ExpectTrue("proxy chooses anchor then exact then no-fragment target", chapters[i].page == targets[i]);
    }
    ExpectTrue("TOC resolution does not repaginate", (size_t)book->GetPageCount() == pages.size());
    for (size_t i = 0; i < pages.size(); ++i) {
      Page *page = book->GetPage((int)i);
      ExpectTrue("TOC resolution preserves page length", (size_t)page->GetLength() == pages[i].size());
      for (int j = 0; j < page->GetLength(); ++j)
        ExpectTrue("TOC resolution preserves every page token", page->GetBuffer()[j] == pages[i][j]);
    }
  }
  book->Close();
  delete book;
}

// H8: documents that end in unclosed tags (expat TAG_MISMATCH) keep their
// pages and still resolve their TOC entries to the right start pages.
void TestUnclosedTagsKeepTocAndTrailingContent() {
  const char *fixture = getenv("TEST_EPUB_UNCLOSED_PATH");
  ExpectTrue("unclosed-tags fixture supplied", fixture != nullptr);
  const std::string path(fixture);
  const size_t slash = path.find_last_of('/');
  Book *book = MakeEpubBook(path.substr(0, slash).c_str(), path.substr(slash + 1).c_str());
  ExpectTrue("unclosed-tags EPUB opens", EpubOpen(book) == 0);
  auto page_with_text = [book](const char *text) -> int {
    for (int i = 0; i < book->GetPageCount(); ++i)
      for (const auto &line : page_text_extract_utils::ExtractTextLinesFromPage(book->GetPage(i)))
        if (line.find(text) != std::string::npos) return i;
    return -1;
  };
  const int starts[] = {page_with_text("START-ONE"), page_with_text("START-TWO"),
                        page_with_text("START-THREE")};
  ExpectTrue("chapter text of the short documents is kept", starts[1] > 0 && starts[2] > starts[1]);
  ExpectTrue("chapter one spans several pages", starts[1] > 1);
  ExpectTrue("trailing paragraph of an erroring document is kept",
             page_with_text("Short three.") == starts[2]);
  const std::vector<ChapterEntry> &chapters = book->GetChapters();
  ExpectTrue("all three TOC entries survive", chapters.size() == 3);
  for (size_t i = 0; i < chapters.size() && i < 3; ++i)
    ExpectTrue("TOC entry resolves to its chapter start page", chapters[i].page == starts[i]);
  book->Close();
  delete book;
}

void TestEpubContentAllocationFailureAndRecovery() {
  char cache_dir[] = "/tmp/3dslibris-epub-allocation-XXXXXX";
  ExpectTrue("allocation failure cache directory", mkdtemp(cache_dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(cache_dir);
  TestCtx tc;
  bool fail_after_first_document = true;
  tc.ctx.on_spine_progress = [](unsigned done, unsigned, void *user_data) {
    if (done == 1 && *static_cast<bool *>(user_data))
      g_reject_nothrow_allocations = true;
  };
  tc.ctx.on_spine_progress_user_data = &fail_after_first_document;
  Book book(tc.ctx);
  book.SetFolderName(TEST_FIXTURES_DIR "/books");
  epub_parser::SetPageReleaseThresholdForTest(0);
  book.SetFileName("basic.epub");
  book.format = FORMAT_EPUB;
  const std::string path = TEST_FIXTURES_DIR "/books/basic.epub";

  g_rejected_nothrow_allocations = 0;
  g_reject_nothrow_allocations = true;
  const int index_rc = epub_parser::Index(&book, path);
  g_reject_nothrow_allocations = false;
  ExpectTrue("metadata works without allocating content layout state", index_rc == 0);
  ExpectTrue("metadata does not attempt a content allocation",
             g_rejected_nothrow_allocations == 0);
  ExpectTrue("metadata does not paginate", book.GetPageCount() == 0);

  const int open_rc = EpubOpen(&book);
  g_reject_nothrow_allocations = false;
  ExpectTrue("content allocation failure is fatal to EPUB open",
             open_rc == XML_ERROR_NO_MEMORY);
  ExpectTrue("failure follows actual first-document parsing", book.GetPageCount() > 0);
  ExpectTrue("failed allocation is handled once", g_rejected_nothrow_allocations == 1);
  ExpectFalse("incomplete EPUB cannot schedule a page cache",
              book.HasPendingEpubPageCacheSave());
  book.Close();

  {
    epub_parser::Preparation prep;
    ExpectTrue("begin visible preparation after allocation failure",
               prep.Begin(&book, path));
    // The first document's last page stays held for a following plate, so
    // wait for the first document's cache step instead of for a page.
    while (prep.GetResult() == epub_parser::Preparation::Pending &&
           std::string(prep.Label()).find("saving") == std::string::npos)
      prep.Step();
    ExpectTrue("preparation parsed the first document",
               std::string(prep.Label()).find("saving") != std::string::npos);
    g_reject_nothrow_allocations = true;
    while (prep.Step() == epub_parser::Preparation::Pending) {
    }
    g_reject_nothrow_allocations = false;
    ExpectTrue("pagination allocation failure remains explicit",
               prep.GetResult() == epub_parser::Preparation::NoMemory);
    ExpectTrue("pagination OOM message identifies pagination",
               std::string(prep.Label()).find("paginate") != std::string::npos);
    prep.Cancel();
  }
  fail_after_first_document = false;
  ExpectTrue("same EPUB recovers after allocation failure", EpubOpen(&book) == 0);
  ExpectTrue("recovery parses both chapter targets", book.GetChapters().size() == 2);
  ExpectTrue("recovery preserves chapter titles",
             book.GetChapters()[0].title == "Chapter One");
  while (book.HasPendingEpubPageCacheSave())
    book.PumpPendingEpubPageCacheSave();
  book.Close();
  const std::string cache_file = CacheFilePath(cache_dir);
  ExpectTrue("remove recovery cache", remove(cache_file.c_str()) == 0);
  epub_page_cache::SetCacheDirForTest(nullptr);
  ExpectTrue("remove allocation failure cache directory", rmdir(cache_dir) == 0);
}

void TestOptionalCacheAllocationFailureKeepsReading() {
  char cache_dir[] = "/tmp/3dslibris-epub-writer-allocation-XXXXXX";
  ExpectTrue("optional writer cache directory", mkdtemp(cache_dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(cache_dir);
  Book *book = MakeEpubBook("/tmp", "3dslibris_cache_roundtrip_book.epub");
  const u32 text[] = {'R', 'e', 'a', 'd'};
  book->AppendPage()->SetBuffer(text, 4);
  book->SetPendingEpubPageCacheSaveWithParams(kCachePx, kCacheLS, kCachePS,
      kCachePI, kCacheOri, kCacheMl, kCacheMr, kCacheMt, kCacheMb, NULL);
  g_rejected_nothrow_allocations = 0;
  g_reject_nothrow_allocations = true;
  book->PumpPendingEpubPageCacheSave();
  g_reject_nothrow_allocations = false;
  ExpectTrue("writer allocation failure was exercised", g_rejected_nothrow_allocations > 0);
  ExpectTrue("cache allocation failure keeps the readable page",
      book->GetPageCount() == 1 && book->GetPage(0)->GetBuffer()[0] == 'R');
  ExpectFalse("failed optional save is not retried every frame", book->HasPendingEpubPageCacheSave());
  book->Close();
  delete book;
  epub_page_cache::SetCacheDirForTest(nullptr);
  ExpectTrue("allocation failure left no cache artifact", rmdir(cache_dir) == 0);
}

// A book whose last document has nothing visible (a back cover with images
// turned off, a blank closing page) must still get a usable page cache.
void TestEmptyLastDocumentKeepsCacheUsable() {
  const char *fixture = getenv("TEST_EPUB_EMPTY_LAST_PATH");
  ExpectTrue("empty last document fixture supplied", fixture != nullptr);
  const std::string path(fixture);
  const size_t slash = path.find_last_of('/');
  char dir[] = "/tmp/3dslibris-empty-last-XXXXXX";
  ExpectTrue("empty last document cache directory", mkdtemp(dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(dir);
  epub_relayout_memo::Clear();
  Book *book = MakeEpubBook(path.substr(0, slash).c_str(),
                            path.substr(slash + 1).c_str());
  const size_t window = 512 * 1024;
  epub_parser::Preparation prep;

  // Short book: opening it again must read the cache, not paginate again.
  epub_parser::SetPageReleaseThresholdForTest(0);
  ExpectTrue("empty last document: first open begins", prep.Begin(book, path));
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  ExpectTrue("empty last document: first open completes",
             prep.GetResult() == epub_parser::Preparation::Complete);
  const int pages = book->GetPageCount();
  ExpectGt("empty last document: book has pages", pages, 3);
  int chapters_past_end = 0;
  for (const auto &chapter : book->GetChapters())
    chapters_past_end += chapter.page >= pages;
  book->Close();
  epub_relayout_memo::Clear();
  bool paginated_again = false;
  ExpectTrue("empty last document: second open begins", prep.Begin(book, path));
  while (prep.Step() == epub_parser::Preparation::Pending)
    paginated_again |=
        std::string(prep.Label()) == "saving cache... B: cancel";
  const bool second_complete =
      prep.GetResult() == epub_parser::Preparation::Complete &&
      book->GetPageCount() == pages;
  book->Close();
  const std::string cache_file = CacheFilePath(dir);
  remove(cache_file.c_str());
  epub_relayout_memo::Clear();

  // Long book: written pages are released, so the cache is the only copy.
  epub_parser::SetPageReleaseThresholdForTest(1);
  ExpectTrue("empty last document: long open begins",
             prep.Begin(book, path, window));
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  epub_parser::SetPageReleaseThresholdForTest(0);
  const bool long_complete =
      prep.GetResult() == epub_parser::Preparation::Complete &&
      book->GetPageCount() == pages;
  fprintf(stderr,
          "empty last document: pages=%d chapters_past_end=%d "
          "second_open_ok=%d paginated_again=%d long_open_ok=%d result=%d\n",
          pages, chapters_past_end, second_complete, paginated_again,
          long_complete, (int)prep.GetResult());
  book->Close();
  delete book;
  remove(cache_file.c_str());
  epub_page_cache::SetCacheDirForTest(nullptr);
  epub_relayout_memo::Clear();
  rmdir(dir);

  ExpectTrue("empty last document: chapters point to existing pages",
             chapters_past_end == 0);
  ExpectTrue("empty last document: second open works", second_complete);
  ExpectFalse("empty last document: second open reuses the cache",
              paginated_again);
  ExpectTrue("empty last document: long book opens", long_complete);
}

} // namespace

// H4: a relayout cancelled after it took the retained results must hand them
// back, so the next relayout of the same file reuses them.
void TestCancelledRelayoutKeepsMemo() {
  char dir[] = "/tmp/3dslibris-memo-cancel-XXXXXX";
  ExpectTrue("memo directory", mkdtemp(dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(dir);
  epub_relayout_memo::Clear();
  TestCtx ctx;
  Book book(ctx.ctx);
  book.format = FORMAT_EPUB;
  book.SetFolderName(TEST_FIXTURES_DIR "/books");
  book.SetFileName("basic.epub");
  const std::string source = TEST_FIXTURES_DIR "/books/basic.epub";
  epub_parser::Preparation prep;
  ExpectTrue("memo: begin first open", prep.Begin(&book, source, 512 * 1024));
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  ExpectTrue("memo: first open completes",
             prep.GetResult() == epub_parser::Preparation::Complete);
  ExpectTrue("memo: first open retains results",
             epub_relayout_memo::SlotBytes() > 0);
  const size_t kept = epub_relayout_memo::SlotBytes();
  const std::string file = CacheFilePath(dir);

  // A relayout (the layout cache of the new size does not exist yet) takes
  // the memo, then is cancelled with B.
  book.Close();
  remove(file.c_str());
  ExpectTrue("memo: begin relayout", prep.Begin(&book, source, 512 * 1024));
  for (unsigned i = 0; i < 1000 && epub_relayout_memo::SlotBytes() > 0 &&
                       prep.GetResult() == epub_parser::Preparation::Pending;
       ++i)
    prep.Step();
  ExpectTrue("memo: relayout took the results",
             epub_relayout_memo::SlotBytes() == 0);
  prep.Cancel();
  ExpectTrue("memo: cancelled relayout hands the results back",
             epub_relayout_memo::SlotBytes() == kept);
  prep.Cancel(); // a repeated cancel must not replace them with an empty memo
  ExpectTrue("memo: repeated cancel keeps the results",
             epub_relayout_memo::SlotBytes() == kept);

  // The next relayout takes them again and finishes.
  book.Close();
  ExpectTrue("memo: begin second relayout", prep.Begin(&book, source, 512 * 1024));
  bool taken = false;
  while (prep.Step() == epub_parser::Preparation::Pending)
    taken |= epub_relayout_memo::SlotBytes() == 0;
  ExpectTrue("memo: second relayout reused the results", taken);
  ExpectTrue("memo: second relayout completes and keeps them",
             prep.GetResult() == epub_parser::Preparation::Complete &&
                 epub_relayout_memo::SlotBytes() > 0);
  book.Close();
  epub_relayout_memo::Clear();
  remove(file.c_str());
  epub_page_cache::SetCacheDirForTest(nullptr);
  rmdir(dir);
}

void TestCooperativePreparation() {
  char dir[] = "/tmp/3dslibris-preparation-XXXXXX";
  ExpectTrue("preparation directory", mkdtemp(dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(dir);
  TestCtx ctx;
  Book book(ctx.ctx);
  book.format = FORMAT_EPUB;
  book.SetFolderName(TEST_FIXTURES_DIR "/books");
  book.SetFileName("basic.epub");
  epub_parser::Preparation prep;
  ExpectTrue("begin preparation",
             prep.Begin(&book, TEST_FIXTURES_DIR "/books/basic.epub"));
  unsigned steps = 0;
  while (prep.Step() == epub_parser::Preparation::Pending)
    ++steps;
  ExpectTrue("preparation completes",
             prep.GetResult() == epub_parser::Preparation::Complete);
  ExpectTrue("preparation yields", steps >= 5);
  ExpectTrue("preparation preserves chapter targets",
             book.GetChapters().size() == 2);
  const unsigned pages = book.GetPageCount();
  const std::string file = CacheFilePath(dir);
  book.Close();
  ExpectTrue(
      "start warm preparation",
      prep.Begin(&book, TEST_FIXTURES_DIR "/books/basic.epub", 128 * 1024));
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  ExpectTrue("warm preparation matches",
             prep.GetResult() == epub_parser::Preparation::Complete &&
                 book.GetPageCount() == pages);
  ExpectTrue("warm preparation attaches residency",
             book.HasReflowPageCache() &&
                 book.IsReflowPageReady(book.GetPosition()));
  book.Close();
  book.SetOpenSessionId(82);
  ExpectTrue("begin memory-limited resident load",
             prep.Begin(&book, TEST_FIXTURES_DIR "/books/basic.epub", 1));
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  ExpectTrue("resident OOM is distinct from I/O error",
             prep.GetResult() == epub_parser::Preparation::NoMemory);
  ExpectTrue("OOM preserves valid cache and opening session",
             access(file.c_str(), R_OK) == 0 && book.GetOpenSessionId() == 82);
  book.Close();
  FILE *corrupt = fopen(file.c_str(), "r+b");
  fseek(corrupt, 28, SEEK_SET);
  const int saved = fgetc(corrupt);
  fseek(corrupt, 28, SEEK_SET);
  fputc(saved ^ 1, corrupt);
  fclose(corrupt);
  book.SetOpenSessionId(83);
  prep.Begin(&book, TEST_FIXTURES_DIR "/books/basic.epub", 128 * 1024);
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  ExpectTrue("corrupt resident cache reparses without losing session",
             prep.GetResult() == epub_parser::Preparation::Complete &&
                 book.GetOpenSessionId() == 83 && book.HasReflowPageCache());
  book.Close();
  remove(file.c_str());
  book.SetOpenSessionId(81);
  prep.Begin(&book, TEST_FIXTURES_DIR "/books/basic.epub", 128 * 1024);
  bool damaged_index = false;
  unsigned prepared_pages = 0;
  for (unsigned i = 0;
       i < 10000 && prep.GetResult() == epub_parser::Preparation::Pending;
       ++i) {
    if (!damaged_index &&
        std::string(prep.Label()) == "checking cache... B: cancel") {
      prepared_pages = book.GetPageCount();
      FILE *fp = fopen(file.c_str(), "r+b");
      ExpectTrue("published cache exists before dropping pages", fp != nullptr);
      fseek(fp, 28, SEEK_SET);
      const int byte = fgetc(fp);
      fseek(fp, 28, SEEK_SET);
      fputc(byte ^ 1, fp);
      fclose(fp);
      damaged_index = true;
    }
    prep.Step();
  }
  ExpectTrue("cold open validates published index before releasing pages",
             damaged_index);
  ExpectTrue("cache validation failure retains complete readable book",
             prep.GetResult() == epub_parser::Preparation::Complete &&
                 prep.PersistenceFailed() && prepared_pages == pages &&
                 book.GetPageCount() == pages && !book.HasReflowPageCache() &&
                 book.GetPage(0)->GetBuffer() != nullptr &&
                 book.GetOpenSessionId() == 81);
  book.Close();
  remove(file.c_str());
  prep.Begin(&book, TEST_FIXTURES_DIR "/books/basic.epub");
  for (unsigned i = 0; i < 4; ++i)
    prep.Step();
  prep.Cancel();
  ExpectTrue("cancel discards partial pages", book.GetPageCount() == 0);
  DIR *d = opendir(dir);
  unsigned files = 0;
  while (dirent *e = readdir(d))
    if (e->d_name[0] != '.')
      ++files;
  closedir(d);
  ExpectTrue("cancel removes temporary", files == 0);

  // Long first open: once the written text exceeds twice the residency
  // window, serialized pages are released and the book is read back from the
  // published cache (Old 3DS heap cannot hold a whole long book).
  // Longest available fixture: needs several pages beyond twice a window
  // that still holds its largest page.
  const char *long_fixture = TEST_FIXTURES_DIR "/books/embedded-styles.epub";
  book.SetFileName("embedded-styles.epub");
  prep.Begin(&book, long_fixture);
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  size_t total = 0, largest = 0;
  for (unsigned i = 0; i < book.GetPageCount(); ++i) {
    const size_t b = 4 * ((size_t)book.GetPage(i)->GetLength() +
                          book.GetPage(i)->GetSearchEvents().size());
    total += b;
    largest = std::max(largest, b);
  }
  std::vector<std::vector<u32>> expected;
  for (unsigned i = 0; i < book.GetPageCount(); ++i)
    expected.push_back(std::vector<u32>(
        book.GetPage(i)->GetBuffer(),
        book.GetPage(i)->GetBuffer() + book.GetPage(i)->GetLength()));
  const size_t chapters = book.GetChapters().size();
  const std::string long_file = CacheFilePath(dir);
  book.Close();
  remove(long_file.c_str());
  const size_t window = 512 * 1024;
  epub_parser::SetPageReleaseThresholdForTest(1);
  ExpectTrue("fixture has several pages to release",
             expected.size() >= 4 && total > largest);
  book.SetOpenSessionId(84);
  prep.Begin(&book, long_fixture, window);
  bool saw_reload = false;
  for (unsigned i = 0;
       i < 10000 && prep.GetResult() == epub_parser::Preparation::Pending;
       ++i) {
    if (std::string(prep.Label()) == "loading cache...")
      saw_reload = true;
    prep.Step();
  }
  ExpectTrue("long cold open reloads from the published cache", saw_reload);
  ExpectTrue("long cold open completes with residency",
             prep.GetResult() == epub_parser::Preparation::Complete &&
                 !prep.PersistenceFailed() && book.HasReflowPageCache() &&
                 book.GetPageCount() == expected.size() &&
                 book.GetOpenSessionId() == 84 &&
                 book.GetChapters().size() == chapters);
  bool same = true;
  for (unsigned i = 0; i < expected.size() && same; ++i) {
    for (unsigned k = 0; k < 64 && !book.IsReflowPageReady(i); ++k) {
      book.RequestReflowPage(i);
      book.AdvanceReflowPageCache();
    }
    Page *page = book.GetPage(i);
    same = book.IsReflowPageReady(i) && page &&
           page->GetLength() == (int)expected[i].size() &&
           (expected[i].empty() ||
            std::equal(expected[i].begin(), expected[i].end(),
                       page->GetBuffer()));
  }
  ExpectTrue("released pages read back identical from the cache", same);
  book.Close();

  // A published cache that cannot be read back after release must fail
  // cleanly, never leave an incomplete book or re-parse in a loop.
  remove(long_file.c_str());
  book.SetOpenSessionId(85);
  prep.Begin(&book, long_fixture, window);
  bool damaged = false;
  for (unsigned i = 0;
       i < 10000 && prep.GetResult() == epub_parser::Preparation::Pending;
       ++i) {
    if (!damaged && std::string(prep.Label()) == "loading cache...") {
      FILE *fp = fopen(long_file.c_str(), "r+b");
      if (fp) {
        fseek(fp, 28, SEEK_SET);
        const int byte = fgetc(fp);
        fseek(fp, 28, SEEK_SET);
        fputc(byte ^ 1, fp);
        fclose(fp);
        damaged = true;
      }
    }
    prep.Step();
  }
  ExpectTrue("damaged reload was exercised", damaged);
  ExpectTrue("damaged reload after release reports an I/O error",
             prep.GetResult() == epub_parser::Preparation::IoError &&
                 book.GetPageCount() == 0 && book.GetOpenSessionId() == 85);
  book.Close();
  remove(long_file.c_str());

  book.SetFileName("basic.epub");
  epub_page_cache::SetCacheDirForTest(nullptr);
  rmdir(dir);
}

static uLong PreparationHash(Book &book) {
  uLong hash = 0;
  for (unsigned i = 0; i < book.GetPageCount(); ++i) {
    Page *page = book.GetPage(i);
    const u32 count = page->GetLength();
    hash = crc32(hash, (const Bytef *)&count, 4);
    hash = crc32(hash, (const Bytef *)page->GetBuffer(), count * 4);
    const auto &events = page->GetSearchEvents();
    const u32 n = events.size();
    hash = crc32(hash, (const Bytef *)&n, 4);
    hash = crc32(hash, (const Bytef *)events.data(), n * 4);
  }
  return hash;
}
void TestRealPreparationFromEnv() {
  const char *source = getenv("REAL_EPUB_PREPARATION_PATH");
  if (!source)
    return;
  char dir[] = "/tmp/3dslibris-real-preparation-XXXXXX";
  ExpectTrue("real preparation directory", mkdtemp(dir) != nullptr);
  epub_page_cache::SetCacheDirForTest(dir);
  const std::string path = source;
  const size_t slash = path.find_last_of('/');
  TestCtx context;
  Book book(context.ctx);
  book.format = FORMAT_EPUB;
  book.SetFolderName(
      slash == std::string::npos ? "." : path.substr(0, slash).c_str());
  book.SetFileName(slash == std::string::npos ? source
                                              : path.substr(slash + 1).c_str());
  epub_parser::Preparation prep;
  ExpectTrue("real cold begin", prep.Begin(&book, path));
  unsigned steps = 0;
  while (prep.Step() == epub_parser::Preparation::Pending &&
         ++steps < 1000000) {
  }
  ExpectTrue("real cold cache published",
             prep.GetResult() == epub_parser::Preparation::Complete &&
                 !prep.PersistenceFailed());
  const unsigned pages = book.GetPageCount();
  const uLong hash = PreparationHash(book);
  const unsigned target = pages / 2;
  Page *page = book.GetPage(target);
  const uLong target_hash =
      crc32(0, (const Bytef *)page->GetBuffer(), page->GetLength() * 4);
  const unsigned target_length = page->GetLength();
  book.Close();
  prep.Begin(&book, path);
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  ExpectTrue("real complete warm content matches",
             prep.GetResult() == epub_parser::Preparation::Complete &&
                 book.GetPageCount() == pages && PreparationHash(book) == hash);
  book.Close();
  book.SetPosition(target);
  prep.Begin(&book, path, 512 * 1024);
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  ExpectTrue("real partial warm complete",
             prep.GetResult() == epub_parser::Preparation::Complete &&
                 book.HasReflowPageCache() && book.GetPosition() == (int)target);
  page = book.GetPage(target);
  ExpectTrue("real partial page bytes match",
             page->GetLength() == (int)target_length &&
                 crc32(0, (const Bytef *)page->GetBuffer(),
                       target_length * 4) == target_hash);
  fprintf(stderr,
          "REAL EPUB preparation pages=%u cold_steps=%u token_crc=%lu "
          "saved_page=%u\n",
          pages, steps, hash, target + 1);
  book.Close();
  const std::string file = CacheFilePath(dir);
  remove(file.c_str());
  epub_page_cache::SetCacheDirForTest(nullptr);
  rmdir(dir);
}

void TestTocReadLocatesOnce() {
  unzFile file = unzOpen(TEST_FIXTURES_DIR "/books/basic.epub");
  ExpectTrue("TOC archive opens", file != nullptr);
  std::string text;
  toc_locates = 0; observe_toc_locates = true;
  const bool ok = epub_package_toc_utils::ReadZipEntryText(
      file, "META-INF/container.xml", text, nullptr, "test", nullptr);
  observe_toc_locates = false;
  ExpectTrue("TOC read keeps content", ok && text.find("container") != std::string::npos);
  ExpectTrue("TOC read locates exactly once", toc_locates == 1);
  ExpectTrue("missing TOC entry fails", !epub_package_toc_utils::ReadZipEntryText(
      file, "missing.xml", text, nullptr, "test", nullptr) && text.empty());
  unzClose(file);
}

// Count visible hyphen tokens in every page; also flatten all tokens so two
// runs can be compared token for token, not only by page count.
static unsigned HyphenTokens(Book &book, std::vector<u32> *all) {
  unsigned dashes = 0;
  for (unsigned i = 0; i < book.GetPageCount(); ++i) {
    Page *page = book.GetPage(i);
    for (u32 j = 0; j < (u32)page->GetLength(); ++j) {
      const u32 token = (u32)page->GetBuffer()[j];
      if (token == (u32)'-') ++dashes;
      if (all) all->push_back(token);
    }
  }
  return dashes;
}
static unsigned CountEpcFiles(const char *dir) {
  unsigned count = 0;
  DIR *d = opendir(dir);
  if (!d) return 0;
  while (dirent *entry = readdir(d)) {
    const std::string name(entry->d_name);
    if (name.size() >= 4 && name.substr(name.size() - 4) == ".epc") ++count;
  }
  closedir(d);
  return count;
}
static void ClearEpcFiles(const char *dir) {
  DIR *d = opendir(dir);
  if (!d) return;
  std::vector<std::string> names;
  while (dirent *entry = readdir(d)) {
    const std::string name(entry->d_name);
    if (name != "." && name != "..") names.push_back(std::string(dir) + "/" + name);
  }
  closedir(d);
  for (const auto &n : names) remove(n.c_str());
}
// One stepwise open of the English fixture. `language` pre-loads the book
// language (as a metadata cache hit would); pages are returned as tokens.
static unsigned OpenHyphenFixture(const char *dir, bool hyphenation,
                                  const char *language,
                                  std::vector<u32> *tokens) {
  epub_page_cache::SetCacheDirForTest(dir);
  bool hyphenation_flag = hyphenation;
  int align = 2;
  TestCtx ctx;
  ctx.ctx.hyphenation = &hyphenation_flag;
  ctx.ctx.text_align_mode = &align;
  Book book(ctx.ctx);
  book.format = FORMAT_EPUB;
  const std::string source = getenv("TEST_EPUB_HYPHEN_PATH");
  const size_t slash = source.find_last_of('/');
  book.SetFolderName(source.substr(0, slash).c_str());
  book.SetFileName(source.substr(slash + 1).c_str());
  if (language) book.SetLanguage(language);
  epub_parser::Preparation prep;
  ExpectTrue("hyphen fixture begins", prep.Begin(&book, source));
  while (prep.Step() == epub_parser::Preparation::Pending) {
  }
  ExpectTrue("hyphen fixture prepared",
             prep.GetResult() == epub_parser::Preparation::Complete);
  const unsigned dashes = HyphenTokens(book, tokens);
  book.Close();
  epub_page_cache::SetCacheDirForTest(nullptr);
  return dashes;
}
void TestHyphenationCacheKeyUsesManifestLanguage() {
  ExpectTrue("hyphen fixture and dictionary configured",
             getenv("TEST_EPUB_HYPHEN_PATH") && getenv("TEST_HYPH_CWD"));
  char old_cwd[4096];
  ExpectTrue("cwd saved", getcwd(old_cwd, sizeof(old_cwd)) != nullptr);
  ExpectTrue("dictionary cwd", chdir(getenv("TEST_HYPH_CWD")) == 0);
  char dir[] = "/tmp/3dslibris-hyph-key-XXXXXX";
  ExpectTrue("hyphen cache dir", mkdtemp(dir) != nullptr);
  char control_dir[] = "/tmp/3dslibris-hyph-ctl-XXXXXX";
  ExpectTrue("control cache dir", mkdtemp(control_dir) != nullptr);

  // Order A/B/C/D from the review.
  std::vector<u32> a, b, c, d;
  const unsigned dash_a = OpenHyphenFixture(dir, true, nullptr, &a);
  ExpectGt("A: hyphenation inserts hyphens", (int)dash_a, 0);
  ExpectTrue("A: one cache entry", CountEpcFiles(dir) == 1);
  const unsigned dash_b = OpenHyphenFixture(dir, true, "en", &b);
  ExpectTrue("B: same hyphens as A", dash_b == dash_a && a == b);
  ExpectTrue("B: shares A's cache entry", CountEpcFiles(dir) == 1);
  const unsigned dash_c = OpenHyphenFixture(dir, false, nullptr, &c);
  ExpectTrue("C: hyphenation off hits no hyphenated pages", dash_c == 0);
  const unsigned dash_d = OpenHyphenFixture(control_dir, false, nullptr, &d);
  ExpectTrue("D: clean control has no hyphens", dash_d == 0);
  ExpectTrue("C and D have the same tokens", c == d);
  ExpectTrue("hyphenation on and off use two entries", CountEpcFiles(dir) == 2);

  // Reverse order: language-preloaded run first, unknown-language run second.
  ClearEpcFiles(dir);
  std::vector<u32> b2, a2;
  OpenHyphenFixture(dir, true, "en", &b2);
  OpenHyphenFixture(dir, true, nullptr, &a2);
  ExpectTrue("reverse order: same tokens, one entry",
             a2 == b2 && b2 == a && CountEpcFiles(dir) == 1);

  // Warm hit with unknown language on a dictionary book still renders hyphens.
  std::vector<u32> warm;
  ExpectTrue("warm reopen keeps hyphens",
             OpenHyphenFixture(dir, true, nullptr, &warm) == dash_a && warm == a);

  // Synchronous open: a hyphenation-off entry must not satisfy a hyphenated
  // open whose language is not known yet.
  ClearEpcFiles(dir);
  OpenHyphenFixture(dir, false, nullptr, nullptr);
  {
    epub_page_cache::SetCacheDirForTest(dir);
    bool on = true;
    int align = 2;
    TestCtx ctx;
    ctx.ctx.hyphenation = &on;
    ctx.ctx.text_align_mode = &align;
    Book book(ctx.ctx);
    book.format = FORMAT_EPUB;
    const std::string source = getenv("TEST_EPUB_HYPHEN_PATH");
    const size_t slash = source.find_last_of('/');
    book.SetFolderName(source.substr(0, slash).c_str());
    book.SetFileName(source.substr(slash + 1).c_str());
    ExpectFalse("sync open succeeds", EpubOpen(&book) != 0);
    std::vector<u32> sync_tokens;
    ExpectTrue("sync open does not reuse the hyphenation-off pages",
               HyphenTokens(book, &sync_tokens) == dash_a && sync_tokens == a);
    book.Close();
    epub_page_cache::SetCacheDirForTest(nullptr);
  }

  ClearEpcFiles(dir);
  ClearEpcFiles(control_dir);
  rmdir(dir);
  rmdir(control_dir);
  ExpectTrue("cwd restored", chdir(old_cwd) == 0);
}

int main() {
  TestTocReadLocatesOnce();
  TestHyphenationCacheKeyUsesManifestLanguage();
  TestRealPreparationFromEnv();
  TestCooperativePreparation();
  TestCancelledRelayoutKeepsMemo();
  TestOptionalCacheAllocationFailureKeepsReading();
  TestEpubContentAllocationFailureAndRecovery();
  TestEmbeddedStylesFromReportedEpub();
  TestStylesheetLinksAreDecodedOnce();
  TestNavSpineOrderAndAnchors();
  TestMissingNavFallsBackToNcxAcrossCache();
  TestUnclosedTagsKeepTocAndTrailingContent();
  TestDeferredTocProxyTargets();
  TestRealEpubOpenFromEnv();
  TestRedundantForcedBreaksLeaveNoBlankPage();
  TestCoverPageIsNotFollowedByBlankPage();
  TestUnclosedChapterTailLeavesNoBlankPage();
  TestPlateAfterShortDocumentTakesFreeScreen();
  TestBandPlateAfterShortDocumentTakesFreeScreen();
  TestTocChapterStartsOnNewPage();
  TestLeadingBlankLineDoesNotPushPlate();
  TestEpubIndexMetadata();
  TestEpubIndexMissingFile();
  TestEpubIndexThenOpen();
  TestEpubPageCacheRoundtrip();
  TestEpubPageCacheHeaderValidation();
  TestEpubStreamCommitAndAbort();
  TestEmptyLastDocumentKeepsCacheUsable();

  fprintf(stderr, "Results: %d/%d passed, %d failed\n", g_pass, g_pass + g_fail,
          g_fail);
  return g_fail > 0 ? 1 : 0;
}
