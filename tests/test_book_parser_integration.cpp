#include <set>
#include "book/book_search_source.h"
#include "reader/footnote_utils.h"
#include "formats/common/reflow_preparation.h"
#include "formats/common/reflow_block_cache.h"
#include "formats/common/xml_book_parser.h"
#include "formats/fb2/fb2_page_cache.h"
#include "formats/fb2/fb2_parser.h"
#include "book/book.h"
#include "book/book_context.h"
#include "book/book_xml.h"
#include "book/book_xml_screen_advance.h"
#include "formats/common/plain_parser.h"
#include "parse.h"
#include "book/book_parser.h"
#include "book/book_renderer.h"
#include "book/book_parse_deps.h"
#include "book/page.h"
#include "formats/common/page_text_extract_utils.h"
#include "formats/common/book_error.h"
#include "formats/djvu/djvu_parser.h"
#include "formats/common/plain_parser.h"
#include "expat.h"
#include "formats/mobi/mobi_text_decode.h"
#include "formats/mobi/mobi_preparation.h"
#include "formats/common/reflow_open_profile.h"
#include "formats/mobi/mobi_page_cache.h"
#include "formats/mobi/mobi_kf8.h"
#include "formats/mobi/mobi_parser.h"
#include "formats/mobi/mobi_toc_finalize.h"
#include "formats/mobi/mobi_toc_apply.h"
#include "formats/mobi/mobi_book_hooks.h"
#include "formats/common/page_cache_utils.h"
#include "book/book_xml_element_style.h"
#include "formats/mobi/mobi_image_token.h"
#include "formats/epub/epub_page_cache.h"
#include <unistd.h>
#include "minizip/unzip.h"
#include "shared/app_flow_utils.h"
#include "shared/open_cancel_poll.h"
#include "shared/status_reporter.h"
#include "shared/cover_decode_utils.h"
#include "shared/stb_image_gif_utils.h"
#include "shared/text_render_layout_utils.h"
#include "shared/text_token_constants.h"
#include "shared/text_token_utils.h"
#include "ui/text.h"
#include "test_assert.h"

#include <algorithm>
#include <cassert>
#include <fstream>
#include <ftw.h>
#include <dirent.h>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <map>
#include <string>
#include <sys/stat.h>
#include <utime.h>
#include <vector>

#undef unzOpen
#undef unzOpen2
#undef unzClose
#undef unzReadCurrentFile
extern "C" unzFile unzOpen(const char *);
extern "C" unzFile unzOpen2(const char *, zlib_filefunc_def *);
extern "C" int unzClose(unzFile);
extern "C" int unzReadCurrentFile(unzFile, void *, unsigned);
static bool reject_zip_reads = false;
extern "C" int ObserveInlineZipRead(unzFile file, void *buffer, unsigned count) {
  return reject_zip_reads ? UNZ_ERRNO : unzReadCurrentFile(file, buffer, count);
}
static unsigned inline_zip_opens = 0, inline_zip_closes = 0;
extern "C" unzFile ObserveInlineZipOpen(const char *path) {
  ++inline_zip_opens;
  return unzOpen(path);
}
extern "C" unzFile ObserveInlineZipOpen2(const char *path, zlib_filefunc_def *def) {
  ++inline_zip_opens;
  return unzOpen2(path, def);
}
extern "C" int ObserveInlineZipClose(unzFile file) {
  ++inline_zip_closes;
  return unzClose(file);
}

#ifndef TEST_FIXTURES_DIR
#define TEST_FIXTURES_DIR "tests/fixtures"
#endif

#ifdef IMAGE_TEST_WRAP_MALLOC
// Exercise real allocation refusal without adding a production injection hook.
static size_t fail_image_allocation = 0;
extern "C" void *__real_malloc(size_t);
extern "C" void *__wrap_malloc(size_t size) {
  if (fail_image_allocation && size == fail_image_allocation) {
    fail_image_allocation = 0;
    return nullptr;
  }
  return __real_malloc(size);
}
#endif

namespace {
bool reject_nothrow_allocations = false;
unsigned rejected_nothrow_allocations = 0;
unsigned cover_decode_calls = 0;
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  if (reject_nothrow_allocations) {
    ++rejected_nothrow_allocations;
    return nullptr;
  }
  return ::operator new(size);
}

namespace stb_image_gif_utils {
unsigned char *LoadFromMemoryForCoverTest(const unsigned char *, int, int *, int *, int *, int);
unsigned char *LoadFromMemory(const unsigned char *data, int size, int *width,
                              int *height, int *channels, int requested_channels) {
  ++cover_decode_calls;
  return LoadFromMemoryForCoverTest(data, size, width, height, channels,
                                    requested_channels);
}
}

namespace {

std::string BookText(Book *book) {
  std::string text;
  for (int p = 0; p < book->GetPageCount(); ++p) {
    const std::vector<std::string> lines =
        page_text_extract_utils::ExtractTextLinesFromPage(book->GetPage(p));
    for (size_t i = 0; i < lines.size(); ++i) {
      text += lines[i];
      text += ' ';
    }
  }
  return text;
}

text_search::Match ExpectSearch(Book *book, const char *phrase, bool expected = true) {
  text_search::Engine engine;
  test::ExpectTrue("format search accepts query", engine.Configure(phrase, true));
  engine.Start(text_search::FromBook(book), {}, false, true);
  unsigned ticks = 0;
  while (engine.GetStatus() == text_search::Searching && ++ticks < 1000000)
    engine.Pump(31);
  test::ExpectTrue("format search terminates", ticks < 1000000);
  test::ExpectTrue(phrase, engine.GetStatus() == (expected ? text_search::Found : text_search::NotFound));
  return engine.GetMatch();
}

std::string EncodeZeroImageBytes(size_t count) {
  std::string encoded((count / 3) * 4, 'A');
  if (count % 3 == 1)
    encoded += "AA==";
  else if (count % 3 == 2)
    encoded += "AAA=";
  return encoded;
}

// Width of the picture whose TEXT_IMAGE_PLAN is at `plan`.
static int PlannedImageWidth(const u32 *plan) {
  InlineImageLayoutPlan out{};
  DecodeInlineImagePlan(plan + 1, 0, &out);
  return out.draw_width;
}

void TestFb2ResourceStorageLimitsAndRecovery() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  const u16 first = book.RegisterInlineImage("fb2:first");
  image_memory::Bytes bytes;
  test::ExpectTrue("store initial FB2 bytes", book.StoreFb2InlineImage("first", "T2xk"));
#ifdef IMAGE_TEST_WRAP_MALLOC
  const std::string replacement = "UmVwbGFjZW1lbnQ=";
  fail_image_allocation = 11;
  test::ExpectFalse("FB2 replacement survives refused payload allocation",
      book.StoreFb2InlineImage("#first", replacement));
  test::ExpectEq("FB2 replacement exercised allocation refusal", fail_image_allocation, (size_t)0);
  test::ExpectTrue("failed FB2 replacement keeps original resource",
      book.ReadInlineImageSource(first, &bytes));
  test::ExpectTrue("failed FB2 replacement preserves original bytes",
      bytes.size() == 3 && std::string((const char *)bytes.data(), bytes.size()) == "Old");
  const u16 missing = book.RegisterInlineImage("fb2:missing");
  fail_image_allocation = 11;
  test::ExpectFalse("new FB2 resource survives refused payload allocation",
      book.StoreFb2InlineImage("missing", replacement));
  test::ExpectEq("new FB2 resource exercised allocation refusal", fail_image_allocation, (size_t)0);
  test::ExpectFalse("refused FB2 resource leaves no readable partial bytes",
      book.ReadInlineImageSource(missing, &bytes));
  test::ExpectTrue("FB2 storage recovers after allocation refusal",
      book.StoreFb2InlineImage("first", replacement));
  test::ExpectTrue("recovered FB2 replacement is readable",
      book.ReadInlineImageSource(first, &bytes));
  test::ExpectTrue("recovered FB2 replacement has complete bytes",
      bytes.size() == 11 && std::string((const char *)bytes.data(), bytes.size()) == "Replacement");
#endif
  const size_t resource_limit = 4u * 1024u * 1024u;
  const std::string full = EncodeZeroImageBytes(resource_limit);
  test::ExpectFalse("FB2 rejects a resource one byte over its limit",
      book.StoreFb2InlineImage("oversized", EncodeZeroImageBytes(resource_limit + 1)));
  for (const char *id : {"first", "second", "third"})
    test::ExpectTrue("FB2 admits resources at exact aggregate limit",
        book.StoreFb2InlineImage(id, full));
  const u16 overflow = book.RegisterInlineImage("fb2:overflow");
  test::ExpectFalse("FB2 rejects aggregate limit plus one byte",
      book.StoreFb2InlineImage("overflow", "AA=="));
  test::ExpectFalse("aggregate rejection publishes no resource",
      book.ReadInlineImageSource(overflow, &bytes));
  test::ExpectTrue("same-sized FB2 replacement fits at aggregate limit",
      book.StoreFb2InlineImage("#first", full));
  test::ExpectTrue("exact-limit FB2 resource remains readable",
      book.ReadInlineImageSource(first, &bytes));
  test::ExpectTrue("exact-limit FB2 resource is complete",
      bytes.size() == resource_limit && bytes[0] == 0 && bytes[resource_limit - 1] == 0);
  image_memory::Bytes again;
  test::ExpectTrue("repeated exact-limit FB2 lookup works",
      book.ReadInlineImageSource(first, &again));
  test::ExpectTrue("repeated FB2 lookup borrows one retained payload",
      again.data() == bytes.data());
  test::ExpectTrue("smaller FB2 replacement releases aggregate budget",
      book.StoreFb2InlineImage("first", "T2xk"));
  test::ExpectTrue("released FB2 budget admits a new resource",
      book.StoreFb2InlineImage("overflow", "AA=="));
  book.ClearInlineImages();
  test::ExpectFalse("cleared FB2 resource cannot be read",
      book.ReadInlineImageSource(first, &bytes));
  test::ExpectTrue("clearing FB2 resources resets the aggregate budget",
      book.StoreFb2InlineImage("first", full));
}

void TestOriginalImageResourceAndDrawBounds() {
  {
    Text text;
    text.capture_rendered_text=true;
    text.display.width=240;text.display.height=400;
    BookContext ctx;ctx.text=&text;Book book(ctx);
    test::ExpectTrue("store alpha reference",book.StoreFb2InlineImage("alpha",
        "iVBORw0KGgoAAAANSUhEUgAAAAIAAAABCAYAAAD0In+KAAAAEUlEQVR4nGNgYGBoYGD4zwAABIcBgPkkc34AAAAASUVORK5CYII="));
    const u16 id=book.RegisterInlineImage("fb2:alpha");
    std::vector<u16> screen(400*400);
    text.screentop=text.screenbottom=screen.data();text.SetScreen(screen.data());
    InlineImageLayoutPlan plan{};plan.draw_width=20;plan.draw_height=10;
    // The framebuffer may contain a gradient or drawing under the image.
    // Changing background colors must work on both cold and cached draws.
    for(int theme=0;theme<2;++theme) {
      const u16 background=theme ? 0x07e0 : 0x001f;
      std::fill(screen.begin(),screen.end(),background);
      text.bgcolor.r=text.bgcolor.g=text.bgcolor.b=theme ? 0 : 255;
      text.SetPen(20,40);
      InlineImageDrawBounds bounds{};
      test::ExpectTrue("draw transparent image",book.DrawInlineImage(&text,id,&plan,0,0,&bounds));
      const size_t row=(size_t)(bounds.y0+bounds.y1)/2*400;
      test::ExpectEq("transparent pixel preserves actual framebuffer",
          screen[row+bounds.x1-1],background);
      test::ExpectEq("partial alpha blends actual framebuffer",
          screen[row+bounds.x0],theme ? 0x03e0 : 0x000f);
    }
  }
  for (unsigned char orientation : {0, 1, 2}) {
    Text text;
    text.capture_rendered_text = true;
    text.landscape = orientation == 2;
    text.display.width = orientation == 2 ? 400 : 240;
    text.display.height = 400; // real square-buffer stride
    std::vector<u16> left(400*400, 0xffff), right(400*400, 0xffff);
    text.screentop = left.data(); text.screenbottom = right.data();
    BookContext ctx; ctx.text = &text; ctx.orientation = &orientation;
    Book book(ctx);
    test::ExpectTrue("store original FB2 resource", book.StoreFb2InlineImage("red", "iVBORw0KGgoAAAANSUhEUgAAABAAAAAICAIAAAB/FOjAAAAAFElEQVR4nGP4z8BAEiJN9agGIhEAJMZ/gd5KfaIAAAAASUVORK5CYII="));
    const u16 image = book.RegisterInlineImage("fb2:red");
    image_memory::Bytes original;
    test::ExpectTrue("read original bytes", book.ReadInlineImageSource(image, &original));
    test::ExpectTrue("original PNG dimensions retained", original.size() > 24 &&
        original[19] == 16 && original[23] == 8);
    image_memory::Bytes borrowed;
    test::ExpectTrue("FB2 original remains owned by book",book.ReadInlineImageSource(image,&borrowed));
    test::ExpectTrue("FB2 source reading avoids a duplicate payload",borrowed.data()==original.data());
    for (int reading_screen = 0; reading_screen < 2; ++reading_screen) {
      const bool is_left = (orientation != 1) == (reading_screen == 0);
      auto &pixels = is_left ? left : right;
      text.SetScreen(pixels.data());
      for (int mode : {0,1,2}) for (int align : {0,1,2}) {
        std::fill(pixels.begin(), pixels.end(), 0xffff);
        text.SetPen(230,40);
        InlineImageLayoutPlan plan{};
        plan.mode = (InlineImageLayoutMode)mode; plan.draw_width = 20; plan.draw_height = 10;
        InlineImageDrawBounds bounds{};
        test::ExpectTrue("draw real source image", book.DrawInlineImage(&text,image,&plan,reading_screen,align,&bounds));
        int x0=400,y0=400,x1=0,y1=0;
        for (int y=0;y<400;++y) for(int x=0;x<400;++x) {
          if (pixels[y*400+x] != 0xffff) {
            test::ExpectTrue("source red survives decode and cache", pixels[y*400+x] == 0xf800);
            x0=std::min(x0,x); y0=std::min(y0,y); x1=std::max(x1,x+1); y1=std::max(y1,y+1);
          }
        }
        test::ExpectTrue("returned bounds equal actual painted pixels",
            bounds.x0==x0 && bounds.y0==y0 && bounds.x1==x1 && bounds.y1==y1);
      }
    }
    test::ExpectTrue("reading original never changes pages", book.GetPageCount() == 0 && book.GetPosition() == 0);
    book.ClearInlineImages();
    test::ExpectFalse("closed resource cannot be reused", book.ReadInlineImageSource(image,&original));
  }
}

void TestImagePathsWithPercentEncoding() {
  const char *folder = getenv("TEST_IMAGE_VIEWER_DIR");
  test::ExpectTrue("percent fixture directory", folder != nullptr);
  const struct {
    const char *name;
    std::vector<std::string> paths;
  } books[] = {
      {"percent.epub",
       {"OEBPS/pics/my picture.png", "OEBPS/pics/svg one.png",
        "OEBPS/literal%41.png", "OEBPS/once%41.png"}},
      {"percent.fb2", {"fb2:my%20id"}},
  };
  for (const auto &expected : books) {
    Text text;
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    book.SetFolderName(folder);
    book.SetFileName(expected.name);
    book.format = app_flow_utils::DetectBookFormat(expected.name);
    test::ExpectEq("open percent book", book_parser::Open(&book), 0);
    test::ExpectEq("percent book images", book.GetInlineImageCount(),
                   (u32)expected.paths.size());
    for (u16 id = 0; id < expected.paths.size(); ++id) {
      const std::string path = *book.GetInlineImagePath(id);
      if (path != expected.paths[id])
        fprintf(stderr, "image %u: %s\n", id, path.c_str());
      test::ExpectTrue("percent image path", path == expected.paths[id]);
      image_memory::Bytes bytes;
      const bool found = book.ReadInlineImageSource(id, &bytes);
      if (!found)
        fprintf(stderr, "not found: %s\n", path.c_str());
      test::ExpectTrue("percent image found", found);
    }
  }
}

void TestLateFigureScreenTransition() {
  const char *folder = getenv("TEST_IMAGE_VIEWER_DIR");
  test::ExpectTrue("figure fixture directory", folder != nullptr);
  for (unsigned char orientation : {0, 1, 2}) {
    Text text;
    text.capture_rendered_text = true;
    text.landscape = orientation == 2;
    text.display.width = orientation == 2 ? 400 : 240;
    text.display.height = 400;
    std::vector<u16> left(400 * 400), right(400 * 400);
    text.screentop = left.data();
    text.screenbottom = right.data();
    BookContext ctx;
    ctx.text = &text;
    ctx.orientation = &orientation;
    Book book(ctx);
    book.SetFolderName(folder);
    book.SetFileName("images.epub");
    const u16 fine = book.RegisterInlineImage("OEBPS/fine.png");
    // Owned wide raster makes destination width, rather than height, limit fit.
    test::ExpectTrue(
        "store wide reference chart",
        book.StoreFb2InlineImage(
            "wide",
            "iVBORw0KGgoAAAANSUhEUgAABLAAAABkCAIAAAAZo16yAAACWUlEQVR4nO3OQQ0AMB"
            "AEofVvupUx"
            "jyNBAHsbAAAAB/UDAAAAEv0AAACARD8AAAAg0Q8AAABI9AMAAAAS/"
            "QAAAIBEPwAAACDRDwAAAEj0"
            "AwAAABL9AAAAgEQ/"
            "AAAAINEPAAAASPQDAAAAEv0AAACARD8AAAAg0Q8AAABI9AMAAAAS/QAAAIBE"
            "PwAAACDRDwAAAEj0AwAAABL9AAAAgEQ/"
            "AAAAINEPAAAASPQDAAAAEv0AAACARD8AAAAg0Q8AAABI"
            "9AMAAAAS/QAAAIBEPwAAACDRDwAAAEj0AwAAABL9AAAAgEQ/"
            "AAAAINEPAAAASPQDAAAAEv0AAACA"
            "RD8AAAAg0Q8AAABI9AMAAAAS/QAAAIBEPwAAACDRDwAAAEj0AwAAABL9AAAAgEQ/"
            "AAAAINEPAAAA"
            "SPQDAAAAEv0AAACARD8AAAAg0Q8AAABI9AMAAAAS/"
            "QAAAIBEPwAAACDRDwAAAEj0AwAAABL9AAAA"
            "gEQ/AAAAINEPAAAASPQDAAAAEv0AAACARD8AAAAg0Q8AAABI9AMAAAAS/"
            "QAAAIBEPwAAACDRDwAA"
            "AEj0AwAAABL9AAAAgEQ/"
            "AAAAINEPAAAASPQDAAAAEv0AAACARD8AAAAg0Q8AAABI9AMAAAAS/QAA"
            "AIBEPwAAACDRDwAAAEj0AwAAABL9AAAAgEQ/"
            "AAAAINEPAAAASPQDAAAAEv0AAACARD8AAAAg0Q8A"
            "AABI9AMAAAAS/QAAAIBEPwAAACDRDwAAAEj0AwAAABL9AAAAgEQ/"
            "AAAAINEPAAAASPQDAAAAEv0A"
            "AACARD8AAAAg8QHXagaeCasYRgAAAABJRU5ErkJggg=="));
    const u16 wide = book.RegisterInlineImage("fb2:wide");
    for (u16 image : {fine, wide})
      for (int screen = 0; screen < 2; ++screen) {
        const bool is_left = (orientation != 1) == (screen == 0);
        text.SetScreen(is_left ? left.data() : right.data());
        const int height = orientation == 2 ? 240 : (is_left ? 400 : 320);
        InlineImageLayoutPlan moved{}, fresh{};
        test::ExpectTrue("plan real late figure",
                         book.PlanInlineImageLayout(
                             &text, image, screen, text.margin.left,
                             height - (image == fine ? 80 : 50), false,
                             INLINE_IMAGE_CONTEXT_FIGURE_WITH_CAPTION, &moved));
        test::ExpectTrue("late figure advances", moved.advance_before);
        if (image == fine)
          test::ExpectTrue("late figure remains readable",
                           moved.draw_height >= 60);
        text.SetScreen(is_left ? right.data() : left.data());
        text.SetPen(text.margin.left, text.margin.top + text.GetHeight());
        test::ExpectTrue("plan real figure after move",
                         book.PlanInlineImageLayout(
                             &text, image, 1 - screen, text.GetPenX(),
                             text.GetPenY(), false,
                             INLINE_IMAGE_CONTEXT_FIGURE_WITH_CAPTION, &fresh));
        test::ExpectEq("moved figure uses destination width", moved.draw_width,
                       fresh.draw_width);
        test::ExpectEq("moved figure uses destination height",
                       moved.draw_height, fresh.draw_height);
        test::ExpectFalse("fresh figure does not advance again",
                          fresh.advance_before);
        InlineImageDrawBounds bounds{};
        test::ExpectTrue(
            "draw real moved figure",
            book.DrawInlineImage(&text, image, &moved, 1 - screen, 0, &bounds));
        test::ExpectEq("draw uses planned width", bounds.x1 - bounds.x0,
                       moved.draw_width);
        test::ExpectEq("draw uses planned height", bounds.y1 - bounds.y0,
                       moved.draw_height);
        const int destination_width =
            orientation == 2 ? (is_left ? 320 : 400) : 240;
        test::ExpectTrue("figure stays inside destination screen",
                         bounds.x1 <= destination_width);
        if (image == wide && orientation == 2) {
          parsedata_t parsed;
          parse_init(&parsed);
          parsed.ts = &text;
          parsed.book = &book;
          parsed.screen = screen;
          parsed.pen.x = text.margin.left;
          parsed.pen.y = 235;
          parse_append_page_byte(&parsed, 'x');
          const char *attrs[] = {"src", "#wide", "width", "50%", nullptr};
          xml::book::start(&parsed, "img", attrs);
          test::ExpectEq("authored image moves to destination screen",
                         parsed.screen, 1 - screen);
          const int authored_width = (destination_width - 24) / 2;
          bool found_width = false;
          for (int i = 0; i + 3 < parsed.buflen; ++i) {
            if (parsed.buf[i] == TEXT_IMAGE_PLAN) {
              found_width = true;
              test::ExpectEq("moved image resolves percentage in destination",
                             PlannedImageWidth(parsed.buf + i), authored_width);
            }
          }
          test::ExpectTrue("moved image is planned in the destination", found_width);
          const int image_height = (100 * authored_width) / 1200;
          test::ExpectEq("moved image consumes newly resolved authored height",
                         parsed.pen.y,
                         text.margin.top + text.GetHeight() + image_height +
                             text.linespacing);
        }
      }
  }
}

// Every newline moves the drawn pen as it moved the paginator's: after a
// picture or a rule, and none is counted at the top of a screen.
void TestDrawnPenFollowsThePaginator() {
  // Before 'Z': a picture, a rule, or nothing (the top of the screen).
  for (const char *before : {"img", "hr", ""}) {
    Text text;
    text.capture_rendered_text = true;
    text.SetPixelSize(14);
    std::vector<u16> top(400 * 400), bottom(400 * 400);
    text.screentop = top.data();
    text.screenbottom = bottom.data();
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    test::ExpectTrue("store block picture", book.StoreFb2InlineImage("block",
        "iVBORw0KGgoAAAANSUhEUgAAAGQAAAA8CAAAAAC1VEASAAAAL0lEQVR42u3NMQEAAAwCIKMb3QR7d0EB0geRSCQSiUQikUgkEolEIpFIJBKJRHIZCLC4pocNrUQAAAAASUVORK5CYII="));
    parsedata_t parsed;
    parse_init(&parsed);
    parsed.ts = &text;
    parsed.book = &book;
    parsed.pen.x = text.margin.left;
    parsed.pen.y = text.margin.top + text.GetHeight();
    const char *none[] = {nullptr};
    const char *image[] = {"src", "#block", nullptr};
    if (before[0]) {
      xml::book::chardata(&parsed, "A", 1);
      xml::book::start(&parsed, before, !strcmp(before, "img") ? image : none);
      xml::book::end(&parsed, before);
    }
    for (int i = 0; i < 2; ++i) {
      xml::book::start(&parsed, "br", none);
      xml::book::end(&parsed, "br");
    }
    xml::book::start(&parsed, "p", none);
    xml::book::chardata(&parsed, "Z", 1);
    xml::book::end(&parsed, "p");
    int paginated = 0;
    // The pen is now below Z by the newlines written after it.
    for (int i = parsed.buflen - 1; i >= 0 && parsed.buf[i] != 'Z'; --i)
      if (parsed.buf[i] == '\n')
        paginated -= text.GetHeight() + text.linespacing;
    paginated += parsed.pen.y;
    Page *page = book.AppendPage();
    page->SetBuffer(parsed.buf, parsed.buflen);
    page->Draw(&text);
    int drawn = 0;
    for (const Text::RenderedGlyph &g : text.rendered_glyphs)
      if (g.codepoint == 'Z')
        drawn = g.y;
    test::ExpectEq(before[0] ? before : "top of screen", drawn, paginated);
    if (!before[0])
      test::ExpectEq("no gap at the top of a screen", drawn,
                     text.margin.top + text.GetHeight());
  }
}

// Preformatted text too: its blank lines do not open a screen.
void TestPreformattedTextDoesNotOpenAScreenWithBlankLines() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  parsedata_t parsed;
  parse_init(&parsed);
  parsed.ts = &text;
  parsed.book = &book;
  parsed.pen.x = text.margin.left;
  parsed.pen.y = text.margin.top + text.GetHeight();
  const char *none[] = {nullptr};
  xml::book::start(&parsed, "pre", none);
  xml::book::chardata(&parsed, "\n\nZ", 3);
  xml::book::end(&parsed, "pre");
  int before = 0;
  for (int i = 0; i < parsed.buflen && parsed.buf[i] != 'Z'; ++i)
    before += parsed.buf[i] == '\n';
  test::ExpectEq("blank lines written before the first text", before, 0);
}

// A justified line can start inside a superscript (a note mark that wrapped). Its
// gaps must be worked out at the size the rest of the line is drawn with.
void TestJustifiedLineStartingInSuperscriptStaysOnScreen() {
  Text text;
  text.capture_rendered_text = true;
  text.SetPixelSize(14);
  std::vector<u16> top(400 * 400), bottom(400 * 400);
  text.screentop = top.data();
  text.screenbottom = bottom.data();
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  parsedata_t parsed;
  parse_init(&parsed);
  parsed.ts = &text;
  parsed.book = &book;
  parsed.pen.x = text.margin.left;
  parsed.pen.y = text.margin.top + text.GetHeight();
  const char *block[] = {"style", "text-align:justify", nullptr};
  const char *none[] = {nullptr};
  const std::string before = "word word word word word ";
  std::string after;
  for (int i = 0; i < 40; ++i)
    after += " word";
  xml::book::start(&parsed, "p", block);
  xml::book::chardata(&parsed, before.c_str(), (int)before.size());
  xml::book::start(&parsed, "sup", none);
  xml::book::chardata(&parsed, "11111111", 8);
  xml::book::end(&parsed, "sup");
  xml::book::chardata(&parsed, after.c_str(), (int)after.size());
  xml::book::end(&parsed, "p");
  Page *page = book.AppendPage();
  page->SetBuffer(parsed.buf, parsed.buflen);
  page->Draw(&text);
  int widest = 0;
  for (const Text::RenderedGlyph &g : text.rendered_glyphs)
    if (g.codepoint > ' ')
      widest = std::max(widest, g.x + g.width);
  test::ExpectTrue("text drawn", widest > 0);
  test::ExpectTrue("no glyph past the right margin",
                   widest <= text.LogicalWidth() - text.margin.right);
}

// Aligned lines are placed from their measured width, which must be the width
// Page::Draw advances: script letters are smaller.
void TestAlignedLinesWithScriptsEndAtTheMargin() {
  struct Case { const char *name; std::vector<u32> line; };
  const Case cases[] = {
      {"superscript mid line",
       {'a', 'b', TEXT_SUPERSCRIPT_ON, '1', '2', TEXT_SUPERSCRIPT_OFF, 'c'}},
      {"superscript opens the line",
       {TEXT_SUPERSCRIPT_ON, '1', '2', TEXT_SUPERSCRIPT_OFF, 'a', 'b'}},
      {"line starts inside a subscript",
       {TEXT_SUBSCRIPT_ON, '1', '\n', '2', '3', TEXT_SUBSCRIPT_OFF, 'a'}},
      {"size change inside a superscript",
       {'a', TEXT_SUPERSCRIPT_ON, '1', TEXT_FONT_SIZE, 28, '2',
        TEXT_SUPERSCRIPT_OFF, 'c'}},
      {"script carried over a screen break",
       {TEXT_SUPERSCRIPT_ON, '1', '\n', TEXT_SCREEN_BREAK, '2', '3',
        TEXT_SUPERSCRIPT_OFF, 'a'}}};
  const u32 aligns[] = {TEXT_PARAGRAPH_RIGHT, TEXT_PARAGRAPH_CENTER,
                        TEXT_PARAGRAPH_JUSTIFY};
  for (const Case &c : cases) {
    for (const u32 align : aligns) {
      Text text;
      text.capture_rendered_text = true;
      text.SetPixelSize(14);
      std::vector<u16> top(400 * 400), bottom(400 * 400);
      text.screentop = top.data();
      text.screenbottom = bottom.data();
      BookContext ctx;
      ctx.text = &text;
      Book book(ctx);
      std::vector<u32> buf(1, align);
      buf.insert(buf.end(), c.line.begin(), c.line.end());
      if (align == TEXT_PARAGRAPH_JUSTIFY) {
        // Only a wrapped line with a gap is stretched.
        buf.insert(buf.end(), {' ', 'z', TEXT_SOFT_WRAP, '\n', 'x'});
      }
      Page *page = book.AppendPage();
      page->SetBuffer(buf.data(), (int)buf.size());
      page->Draw(&text);
      // The last line, or the stretched one before the closing 'x'.
      size_t n = text.rendered_glyphs.size();
      if (align == TEXT_PARAGRAPH_JUSTIFY) {
        test::ExpectTrue("justified line drawn", n > 1);
        --n;
      }
      const Text::RenderedGlyph last = text.rendered_glyphs[n - 1];
      int start = last.x;
      for (size_t i = n; i-- > 0 && text.rendered_glyphs[i].y >= last.y - 12 &&
                         text.rendered_glyphs[i].screen == last.screen;)
        start = std::min(start, text.rendered_glyphs[i].x);
      const int right = text.LogicalWidth() - text.margin.right;
      const std::string label =
          std::string(c.name) + " align " + std::to_string(align);
      if (align == TEXT_PARAGRAPH_RIGHT)
        test::ExpectEq(label.c_str(), last.x + last.width, right);
      else if (align == TEXT_PARAGRAPH_JUSTIFY)
        test::ExpectEq(label.c_str(), last.x + last.width, right - 2);
      else
        test::ExpectTrue(label.c_str(),
                         std::abs((start - text.margin.left) -
                                  (right - last.x - last.width)) <= 1);
    }
  }
}

// A block's right margin is kept when its lines are aligned, not only when
// they are wrapped.
void TestAlignedTextKeepsTheBlockRightMargin() {
  std::string latin, hebrew;
  for (int i = 0; i < 40; ++i) {
    latin += "word ";
    hebrew += "\xd7\x90\xd7\x91\xd7\x92 ";
  }
  struct Case { const char *name, *style; const std::string *words; bool item; };
  const Case cases[] = {
      {"justify", "text-align:justify;margin-right:20px", &latin, false},
      {"right", "text-align:right;margin-right:20px", &latin, false},
      {"center", "text-align:center;margin-right:20px", &latin, false},
      {"right to left", "margin-right:20px", &hebrew, false},
      // The marker starts the item's first line.
      {"list item", "text-align:justify;margin-right:20px", &latin, true}};
  for (const Case &c : cases) {
    Text text;
    text.capture_rendered_text = true;
    text.SetPixelSize(14);
    std::vector<u16> top(400 * 400), bottom(400 * 400);
    text.screentop = top.data();
    text.screenbottom = bottom.data();
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    parsedata_t parsed;
    parse_init(&parsed);
    parsed.ts = &text;
    parsed.book = &book;
    parsed.pen.x = text.margin.left;
    parsed.pen.y = text.margin.top + text.GetHeight();
    const char *block[] = {"style", c.style, nullptr};
    const char *none[] = {nullptr};
    // A list item has no margins of its own; it keeps the outer block's.
    const char *tag = c.item ? "li" : "p";
    if (c.item) {
      xml::book::start(&parsed, "div", block);
      xml::book::start(&parsed, "ul", none);
    }
    xml::book::start(&parsed, tag, c.item ? none : block);
    xml::book::chardata(&parsed, c.words->c_str(), (int)c.words->size());
    xml::book::end(&parsed, tag);
    Page *page = book.AppendPage();
    page->SetBuffer(parsed.buf, parsed.buflen);
    page->Draw(&text);
    std::map<int, int> ends;  // row -> right end of its last visible glyph
    for (const Text::RenderedGlyph &g : text.rendered_glyphs)
      if (g.codepoint > ' ')
        ends[g.y] = std::max(ends[g.y], g.x + g.width);
    test::ExpectTrue("several rows", ends.size() > 3);
    const int limit = text.LogicalWidth() - text.margin.right - 20;
    int widest = 0;
    for (const auto &row : ends)
      widest = std::max(widest, row.second);
    test::ExpectTrue(c.name, widest <= limit);
    if (!strcmp(c.name, "justify") || c.item)
      // The wrap limit keeps two pixels back; the last row is not stretched.
      test::ExpectTrue("justified row ends at the limit",
                       abs(ends.begin()->second - (limit - 2)) <= 1);
    if (!strcmp(c.name, "right") || !strcmp(c.name, "right to left"))
      // A wrapped row keeps its trailing space in the measured width.
      test::ExpectTrue("flush row ends by the limit",
                       widest >= limit - 2 - 8);
  }
}

// The number that follows a token is not a character: an image or link id of
// 9, 10, 17 or 32 lays the page out like any other.
void TestTokenArgumentsAreNotReadAsText() {
  const auto layout = [](u16 n) {
    Text text;
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    test::ExpectTrue("store ornament", book.StoreFb2InlineImage("ornament",
        "iVBORw0KGgoAAAANSUhEUgAAACgAAAAOCAAAAAB4YAGaAAAAEklEQVR42mNwIBIw"
        "jCocVYgOAP9ijAFMxvfYAAAAAElFTkSuQmCC"));
    for (int i = 0; book.RegisterInlineImage("filler" + std::to_string(i)) <
                    n - 1; ++i) {
    }
    for (int i = 0; book.RegisterInlineLinkHref("filler" + std::to_string(i)) <
                    n - 1; ++i) {
    }
    parsedata_t parsed;
    parse_init(&parsed);
    parsed.ts = &text;
    parsed.book = &book;
    parsed.docpath = "a.xhtml";
    parsed.pen.x = text.margin.left;
    parsed.pen.y = text.margin.top + text.GetHeight();
    const char *none[] = {nullptr};
    const char *image[] = {"src", "#ornament", nullptr};
    const char *link[] = {"href", "#x", nullptr};
    const auto words = [&](const char *s) {
      xml::book::chardata(&parsed, s, (int)strlen(s));
    };
    const auto element = [&](const char *name, const char **attr,
                             const char *body) {
      xml::book::start(&parsed, name, attr);
      if (body)
        words(body);
      xml::book::end(&parsed, name);
    };
    xml::book::start(&parsed, "p", none);
    words("see ");
    element("img", image, nullptr);
    words(". then ");
    element("img", image, nullptr);
    words(" after ");
    element("a", link, " linked");
    xml::book::end(&parsed, "p");
    xml::book::start(&parsed, "pre", none);
    words("x ");
    element("a", link, "code");
    words(" more");
    xml::book::end(&parsed, "pre");
    // A block that starts after a picture on its own.
    element("div", none, nullptr);
    xml::book::start(&parsed, "div", none);
    element("img", image, nullptr);
    xml::book::end(&parsed, "div");
    element("div", none, "below");
    std::vector<u32> out(parsed.buf, parsed.buf + parsed.buflen);
    // The ids themselves differ from run to run.
    for (size_t i = 0; i + 1 < out.size();
         i = text_token_utils::NextToken(out.data(), out.size(), i))
      if (out[i] == TEXT_IMAGE || out[i] == TEXT_LINK_START)
        out[i + 1] = out[i + 1] == n ? 0 : 0xDEAD;
    return out;
  };
  const std::vector<u32> reference = layout(11);
  for (int n : {9, 10, 17, 32})
    test::ExpectTrue(("page with token argument " + std::to_string(n)).c_str(),
                     layout((u16)n) == reference);

  // Smaller letters that close after a line break restores the size of the
  // book, so with letters of 9, 10 or 32 pixels the page ends in that number.
  const auto breaks = [](int size) {
    Text text;
    text.SetPixelSize(size);
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    parsedata_t parsed;
    parse_init(&parsed);
    parsed.ts = &text;
    parsed.book = &book;
    parsed.pen.x = text.margin.left;
    parsed.pen.y = text.margin.top + text.GetHeight();
    const char *none[] = {nullptr};
    xml::book::start(&parsed, "body", none);
    xml::book::start(&parsed, "div", none);
    xml::book::start(&parsed, "small", none);
    xml::book::chardata(&parsed, "x", 1);
    xml::book::start(&parsed, "br", none);
    xml::book::end(&parsed, "br");
    xml::book::end(&parsed, "small");
    xml::book::start(&parsed, "div", none);
    xml::book::chardata(&parsed, "y", 1);
    int lines = 0;
    for (int i = 0; i < parsed.buflen;
         i = (int)text_token_utils::NextToken(parsed.buf, parsed.buflen, i))
      lines += parsed.buf[i] == '\n';
    return lines;
  };
  for (int size : {9, 10, 32})
    test::ExpectEq(("lines before a block at " + std::to_string(size)).c_str(),
                   breaks(size), breaks(11));
  // The size written after the break does not hide that the line ended.
  test::ExpectEq("one break before a block after a size change", breaks(11), 1);

  parsedata_t parsed;
  parse_init(&parsed);
  parsed.linebegan = true;
  for (u32 word : {(u32)'a', (u32)TEXT_LINK_START, (u32)10})
    parse_append_page_byte(&parsed, word);
  test::ExpectTrue("link 10 does not end the line",
                   book_xml_screen_advance::IsMidLine(&parsed));
  parse_reset_page_buffer(&parsed);
  for (u32 word : {(u32)'a', (u32)TEXT_IMAGE, (u32)10, (u32)'\n'})
    parse_append_page_byte(&parsed, word);
  test::ExpectTrue("image 10 is not a blank line",
                   !book_xml_screen_advance::Blankline(&parsed));
}

// With the smallest letters a page fills its buffer before its screens: it has
// to end there, not drop the rest of the line.
void TestFullPageBufferLosesNoText() {
  const auto lost = [](int size, const char *tag, const char *style,
                       bool coloured, int words, bool dense = false,
                       const char *between = " and ") {
    Text text;
    text.SetPixelSize(size);
    text.linespacing = 0;
    // The stand-in letters are wide: narrow margins hold as many on a page as
    // the real ones do.
    text.margin.left = text.margin.right = 2;
    text.margin.top = text.margin.bottom = 2;
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    parsedata_t parsed;
    parse_init(&parsed);
    parsed.ts = &text;
    parsed.book = &book;
    parsed.pen.x = text.margin.left;
    parsed.pen.y = text.margin.top + text.GetHeight();
    const char *none[] = {nullptr};
    const char *block[] = {"style", style, nullptr};
    const char *colour[] = {"style", "color:#008800;font-weight:bold", nullptr};
    const char *other[] = {
        "style", "color:#000088;font-style:italic;text-decoration:underline",
        nullptr};
    const auto say = [&](const std::string &s) {
      xml::book::chardata(&parsed, s.c_str(), (int)s.size());
    };
    xml::book::start(&parsed, "body", none);
    xml::book::start(&parsed, tag, block);
    std::string all;
    char word[8];
    for (int i = 0; i < words; ++i) {
      snprintf(word, sizeof(word), "W%04d", i);
      if (dense) {
        // Every letter in a colour of its own, more than a line start allows
        // for.
        const std::string line =
            std::string(word) + (coloured ? "abcdefghijklmnopqrstuvwxyz0123456789\n" : " ");
        for (size_t c = 0; c < line.size(); ++c) {
          xml::book::start(&parsed, "span", c % 2 ? colour : other);
          say(line.substr(c, 1));
          xml::book::end(&parsed, "span");
        }
      } else if (coloured) {
        // One highlighted line of code: a colour change every few letters.
        for (const char *token : {"if", " i", "[", "j", "] == ", "0", ": ",
                                  "f", "(", "i", ", "}) {
          xml::book::start(&parsed, "span", colour);
          say(token);
          xml::book::end(&parsed, "span");
        }
        say(std::string(word) + ")\n");
      } else {
        all += std::string(word) + between;
      }
    }
    if (!coloured && !dense)
      say(all);
    xml::book::end(&parsed, tag);
    std::string laid;
    const auto read = [&](const u32 *buf, int len) {
      for (int i = 0; i < len;
           i = (int)text_token_utils::NextToken(buf, len, i))
        if (buf[i] > ' ' && buf[i] < 128)
          laid += (char)buf[i];
    };
    for (int i = 0; i < book.GetPageCount(); ++i)
      read(book.GetPage(i)->GetBuffer(), book.GetPage(i)->GetLength());
    read(parsed.buf, parsed.buflen);
    int missing = 0;
    for (int i = 0; i < words; ++i) {
      snprintf(word, sizeof(word), "W%04d", i);
      // The end of a line is what a full buffer drops.
      missing += laid.find(dense && coloured
                               ? word + std::string(
                                     "abcdefghijklmnopqrstuvwxyz0123456789")
                               : std::string(word)) == std::string::npos;
    }
    return missing;
  };
  test::ExpectEq("words lost, left aligned",
                 lost(8, "p", "margin:0", false, 2400), 0);
  test::ExpectEq("words lost, justified",
                 lost(8, "p", "margin:0;text-align:justify", false, 2400), 0);
  // Right-to-left words take the other line builder.
  test::ExpectEq("words lost beside Hebrew",
                 lost(8, "p", "margin:0", false, 2400, false,
                      " \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d "), 0);
  test::ExpectEq("coloured code lines lost",
                 lost(9, "pre", "margin:0", true, 400), 0);
  test::ExpectEq("densely coloured code lines lost",
                 lost(9, "pre", "margin:0", true, 100, true), 0);
  test::ExpectEq("densely coloured words lost",
                 lost(8, "p", "margin:0", false, 600, true), 0);
}

// Two breaks are still a blank line when a size change follows them, so a
// block that avoids splitting does not force a page there.
void TestSizeChangeKeepsTheBlankLine() {
  const auto screens = [](const char *inline_tag) {
    Text text;
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    parsedata_t parsed;
    parse_init(&parsed);
    parsed.ts = &text;
    parsed.book = &book;
    parsed.pen.x = text.margin.left;
    parsed.pen.y = text.margin.top + text.GetHeight();
    const char *none[] = {nullptr};
    const char *avoid[] = {"style", "page-break-inside:avoid", nullptr};
    xml::book::start(&parsed, "body", none);
    xml::book::start(&parsed, inline_tag, none);
    xml::book::chardata(&parsed, "a", 1);
    for (int i = 0; i < 2; ++i) {
      xml::book::start(&parsed, "br", none);
      xml::book::end(&parsed, "br");
    }
    xml::book::end(&parsed, inline_tag);
    xml::book::start(&parsed, "section", avoid);
    xml::book::chardata(&parsed, "b", 1);
    int found = 0;
    for (int i = 0; i < parsed.buflen;
         i = (int)text_token_utils::NextToken(parsed.buf, parsed.buflen, i))
      found += parsed.buf[i] == TEXT_SCREEN_BREAK;
    return found;
  };
  test::ExpectEq("screen breaks without a size change", screens("span"), 0);
  test::ExpectEq("screen breaks after a size change", screens("small"), 0);
}

// A picture starts below the tails of the line above, whatever its size.
void TestPictureClearsLargerLettersAbove() {
  // 100x80: too tall to sit inside a line, even a heading's.
  const char *block =
      "iVBORw0KGgoAAAANSUhEUgAAAGQAAABQCAAAAADKYo8zAAAAN0lEQVR42u3NMQEAAAwCIHPa"
      "P4gt9gwKkB6IRCKRSCQSiUQikUgkEolEIpFIJBKJRCKRSCS/kgEM1f0XVHoUigAAAABJRU5E"
      "rkJggg==";
  for (const unsigned char orientation : {0, 2})
    for (const char *above : {"h1", "big", "inside h1", "body"}) {
      Text text;
      text.capture_rendered_text = true;
      text.SetPixelSize(14);
      std::vector<u16> top(400 * 400), bottom(400 * 400);
      text.screentop = top.data();
      text.screenbottom = bottom.data();
      BookContext ctx;
      ctx.text = &text;
      ctx.orientation = &orientation;
      Book book(ctx);
      test::ExpectTrue("store picture",
                       book.StoreFb2InlineImage("block", block));
      parsedata_t parsed;
      parse_init(&parsed);
      parsed.ts = &text;
      parsed.book = &book;
      parsed.pen.x = text.margin.left;
      parsed.pen.y = text.margin.top + text.GetHeight();
      const char *none[] = {nullptr};
      const char *image[] = {"src", "#block", nullptr};
      const auto start = [&](const char *name, const char **attr) {
        xml::book::start(&parsed, name, attr);
      };
      const auto end = [&](const char *name) {
        xml::book::end(&parsed, name);
      };
      const auto picture = [&]() {
        start("img", image);
        end("img");
      };
      start("body", none);
      const std::string kind = above;
      if (kind == "inside h1") {
        start("h1", none);
        xml::book::chardata(&parsed, "A", 1);
        picture();
        end("h1");
      } else {
        const char *outer = kind == "h1" ? "h1" : "p";
        start(outer, none);
        if (kind == "big")
          start("big", none);
        xml::book::chardata(&parsed, "A", 1);
        if (kind == "big")
          end("big");
        end(outer);
        start("p", none);
        picture();
        end("p");
      }
      start("p", none);
      xml::book::chardata(&parsed, "Z", 1);
      end("p");
      int paginated = parsed.pen.y;
      for (int i = parsed.buflen - 1; i >= 0 && parsed.buf[i] != 'Z'; --i)
        if (parsed.buf[i] == '\n')
          paginated -= text.GetHeight() + text.linespacing;
      Page *page = book.AppendPage();
      page->SetBuffer(parsed.buf, parsed.buflen);
      page->Draw(&text);
      int baseline = 0, after = 0, line_size = 0;
      for (const Text::RenderedGlyph &g : text.rendered_glyphs) {
        if (g.codepoint == 'A') {
          baseline = g.y;
        }
        if (g.codepoint == 'Z')
          after = g.y;
      }
      // The size the line above was set in.
      for (int i = 0; i + 1 < parsed.buflen && !line_size; ++i)
        if (parsed.buf[i] == TEXT_FONT_SIZE)
          line_size = parsed.buf[i + 1];
      int image_top = -1;
      for (const auto &entry : page->GetRenderedSelectables())
        if (entry.kind == Page::IMAGE)
          image_top = entry.bounds.y0;
      const std::string label = kind + " o" + std::to_string(orientation);
      // Its tails reach a quarter of the size, in the stub's letters.
      test::ExpectEq((label + " picture top").c_str(), image_top,
                     baseline + (line_size ? line_size : 14) / 4);
      test::ExpectEq((label + " text after it").c_str(), after, paginated);
    }
  // The plain-text path, under a line of 21 pixel letters.
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectTrue("store picture", book.StoreFb2InlineImage("block", block));
  parsedata_t parsed;
  parse_init(&parsed);
  parsed.ts = &text;
  parsed.book = &book;
  parsed.pen.x = text.margin.left;
  parsed.pen.y = text.margin.top + 40;
  for (u32 word : {(u32)TEXT_FONT_SIZE, (u32)21, (u32)'A', (u32)TEXT_FONT_SIZE,
                   (u32)14, (u32)'\n'})
    parse_append_page_byte(&parsed, word);
  plain_parser::MakeContinueCallbacks().append_inline_image_to_parsedata(
      &parsed, book.RegisterInlineImage("fb2:block"),
      INLINE_IMAGE_CONTEXT_DEFAULT);
  test::ExpectEq("plain text picture gap",
                 (int)((parsed.buf[7] & (TEXT_IMAGE_PLAN_FLAG - 1)) >> 4),
                 21 / 4 - text.linespacing);
}

// A picture is six words: on a nearly full page they go whole to the next one.
void TestPictureWordsAreNeverCutByThePageLimit() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectTrue("store ornament", book.StoreFb2InlineImage("ornament",
      "iVBORw0KGgoAAAANSUhEUgAAACgAAAAOCAAAAAB4YAGaAAAAEklEQVR42mNwIBIw"
      "jCocVYgOAP9ijAFMxvfYAAAAAElFTkSuQmCC"));
  const char *image[] = {"src", "#ornament", nullptr};
  for (int screen = 0; screen < 2; ++screen)
    for (int room = 0; room < 9; ++room) {
      parsedata_t parsed;
      parse_init(&parsed);
      parsed.ts = &text;
      parsed.book = &book;
      parsed.screen = screen;
      parsed.pen.x = text.margin.left;
      parsed.pen.y = text.margin.top + text.GetHeight();
      while (parsed.buflen < PAGEBUFSIZE - room)
        parse_append_page_byte(&parsed, 'x');
      xml::book::start(&parsed, "img", image);
      bool whole = false;
      for (int i = 0; i + 5 < parsed.buflen; ++i)
        whole = whole || (parsed.buf[i] == TEXT_IMAGE_PLAN &&
                          parsed.buf[i + 4] == TEXT_IMAGE);
      test::ExpectTrue("picture token is whole", whole);
    }
  // The plain-text path, with a line that the picture has to leave.
  const u16 id = book.RegisterInlineImage("fb2:ornament");
  for (int room = 0; room < 9; ++room) {
    parsedata_t parsed;
    parse_init(&parsed);
    parsed.ts = &text;
    parsed.book = &book;
    parsed.pen.x = 230;
    parsed.pen.y = text.margin.top + text.GetHeight();
    parsed.linebegan = true;
    while (parsed.buflen < PAGEBUFSIZE - room)
      parse_append_page_byte(&parsed, 'x');
    plain_parser::MakeContinueCallbacks().append_inline_image_to_parsedata(
        &parsed, id, INLINE_IMAGE_CONTEXT_DEFAULT);
    bool whole = false;
    for (int i = 0; i + 5 < parsed.buflen; ++i)
      whole = whole || (parsed.buf[i] == TEXT_IMAGE_PLAN &&
                        parsed.buf[i + 4] == TEXT_IMAGE);
    test::ExpectTrue("plain text picture token is whole", whole);
  }
}

// The paginator counts a centred line from the margin, so a picture it left on
// the line must be drawn there. Planned again from the centred pen it moved to
// a row nobody had counted, pushing the rest of the screen down.
void TestPictureStaysOnTheRowItWasPaginated() {
  Text text;
  text.capture_rendered_text = true;
  text.SetPixelSize(14);
  std::vector<u16> top(400 * 400), bottom(400 * 400);
  text.screentop = top.data();
  text.screenbottom = bottom.data();
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectTrue("store ornament", book.StoreFb2InlineImage("ornament",
      "iVBORw0KGgoAAAANSUhEUgAAACgAAAAOCAAAAAB4YAGaAAAAEklEQVR42mNwIBIw"
      "jCocVYgOAP9ijAFMxvfYAAAAAElFTkSuQmCC"));
  parsedata_t parsed;
  parse_init(&parsed);
  parsed.ts = &text;
  parsed.book = &book;
  parsed.pen.x = text.margin.left;
  parsed.pen.y = text.margin.top + text.GetHeight();
  const char *centred[] = {"style", "text-align:center;margin:0", nullptr};
  const char *plain[] = {"style", "margin:0", nullptr};
  const char *image[] = {"src", "#ornament", nullptr};
  xml::book::start(&parsed, "p", centred);
  xml::book::chardata(&parsed, "AAAAAAAAAAAAAAAAAAAA", 20);
  xml::book::start(&parsed, "img", image);
  xml::book::end(&parsed, "img");
  xml::book::end(&parsed, "p");
  xml::book::start(&parsed, "p", plain);
  xml::book::chardata(&parsed, "Z", 1);
  xml::book::end(&parsed, "p");
  int rows = 0;
  for (int i = 0; i < parsed.buflen; ++i)
    rows += parsed.buf[i] == '\n';
  Page *page = book.AppendPage();
  page->SetBuffer(parsed.buf, parsed.buflen);
  page->Draw(&text);
  int heading_y = 0, z_y = 0;
  for (const Text::RenderedGlyph &g : text.rendered_glyphs) {
    if (g.codepoint == 'A')
      heading_y = g.y;
    if (g.codepoint == 'Z')
      z_y = g.y;
  }
  int image_top = -1;
  for (const auto &entry : page->GetRenderedSelectables())
    if (entry.kind == Page::IMAGE)
      image_top = entry.bounds.y0;
  test::ExpectEq("picture is drawn on the heading's row", image_top,
                 heading_y - text.GetHeight());
  test::ExpectEq("following text is where it was paginated", z_y,
                 heading_y + rows * (text.GetHeight() + text.linespacing));
}

// A centred or right-aligned line is placed by everything on it, pictures
// included, so none leaves the screen and both margins come out as intended.
void TestAlignedLineCountsItsPictures() {
  const char *ornament =
      "iVBORw0KGgoAAAANSUhEUgAAACgAAAAOCAAAAAB4YAGaAAAAEklEQVR42mNwIBIw"
      "jCocVYgOAP9ijAFMxvfYAAAAAElFTkSuQmCC";
  const std::string words(20, 'A');
  struct Case { const char *align, *before; int pictures; const char *after; };
  const Case cases[] = {{"center", words.c_str(), 1, ""},
                        {"center", "", 1, words.c_str()},
                        {"center", "", 2, ""},
                        {"center", "AAAA", 1, "AAAA"},
                        {"right", "", 1, words.c_str()},
                        {"right", words.c_str(), 1, ""}};
  for (const Case &c : cases) {
    Text text;
    text.capture_rendered_text = true;
    text.SetPixelSize(14);
    std::vector<u16> top(400 * 400), bottom(400 * 400);
    text.screentop = top.data();
    text.screenbottom = bottom.data();
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    test::ExpectTrue("store ornament",
                     book.StoreFb2InlineImage("ornament", ornament));
    parsedata_t parsed;
    parse_init(&parsed);
    parsed.ts = &text;
    parsed.book = &book;
    parsed.pen.x = text.margin.left;
    parsed.pen.y = text.margin.top + text.GetHeight();
    const std::string style =
        std::string("margin:0;text-align:") + c.align;
    const char *aligned[] = {"style", style.c_str(), nullptr};
    const char *image[] = {"src", "#ornament", nullptr};
    xml::book::start(&parsed, "p", aligned);
    if (*c.before)
      xml::book::chardata(&parsed, c.before, (int)strlen(c.before));
    for (int n = 0; n < c.pictures; ++n) {
      xml::book::start(&parsed, "img", image);
      xml::book::end(&parsed, "img");
    }
    if (*c.after)
      xml::book::chardata(&parsed, c.after, (int)strlen(c.after));
    xml::book::end(&parsed, "p");
    Page *page = book.AppendPage();
    page->SetBuffer(parsed.buf, parsed.buflen);
    page->Draw(&text);
    int left = 1000, right = 0;
    for (const Text::RenderedGlyph &g : text.rendered_glyphs)
      if (g.codepoint == 'A') {
        left = std::min(left, g.x);
        right = std::max(right, g.x + g.width);
      }
    for (const auto &entry : page->GetRenderedSelectables())
      if (entry.kind == Page::IMAGE) {
        left = std::min(left, (int)entry.bounds.x0);
        right = std::max(right, (int)entry.bounds.x1);
      }
    const int screen_right = text.display.width - text.margin.right;
    test::ExpectTrue("aligned line stays inside its margins",
                     left >= text.margin.left && right <= screen_right);
    const int slack = !strcmp(c.align, "right")
                          ? screen_right - right
                          : (screen_right - right) - (left - text.margin.left);
    test::ExpectTrue("aligned line is placed by its whole width",
                     slack >= -1 && slack <= 1);
  }
}

void TestReadingGeometryParserBoundaries() {
  for (unsigned char orientation : {0, 1, 2}) {
    for (int reading_screen = 0; reading_screen < 2; ++reading_screen) {
      Text text;
      text.display.width = 240; // Legacy display stays portrait in production.
      BookContext ctx;
      ctx.text = &text;
      ctx.orientation = &orientation;
      Book book(ctx);
      parsedata_t parsed;
      parse_init(&parsed);
      parsed.ts = &text;
      parsed.book = &book;
      parsed.screen = reading_screen;
      parsed.pen.x = text.margin.left;
      parsed.pen.y = text.margin.top + text.GetHeight();
      const int width = orientation == 2 ? (reading_screen == 0 ? 400 : 320) : 240;
      const char *rule_attrs[] = {"style", "width:50%;text-align:right", nullptr};
      xml::book::start(&parsed, "hr", rule_attrs);
      bool found_rule = false;
      for (int i = 0; i + 2 < parsed.buflen; ++i) {
        if (parsed.buf[i] != TEXT_HR_BOUNDS)
          continue;
        found_rule = true;
        test::ExpectEq("HR reaches current screen's right margin",
                       (int)parsed.buf[i + 2], width - text.margin.right);
        test::ExpectEq("HR percentage uses current content width",
                       (int)(parsed.buf[i + 2] - parsed.buf[i + 1]),
                       (width - text.margin.left - text.margin.right) / 2);
      }
      test::ExpectTrue("XML emits a visible HR", found_rule);
      xml::book::end(&parsed, "hr");
      const char *block_attrs[] = {"style", "margin-left:10%;margin-top:0", nullptr};
      xml::book::start(&parsed, "p", block_attrs);
      test::ExpectEq("block percentage uses reading width",
                     parsed.block_margin_left, width / 10);
      xml::book::end(&parsed, "p");
      const char *heading_attrs[] = {"style", "margin-left:10%;margin-top:0", nullptr};
      xml::book::start(&parsed, "h2", heading_attrs);
      test::ExpectEq("heading percentage uses reading width",
                     parsed.block_margin_left, width / 10);
      xml::book::end(&parsed, "h2");
      // A real resource gives the image handler metadata without file fixtures.
      // It is wider than any screen, so the authored width decides its size.
      test::ExpectTrue("store width-test resource", book.StoreFb2InlineImage("width",
          "iVBORw0KGgoAAAANSUhEUgAAAeAAAADwCAAAAAD9HuhmAAABdklEQVR42u3RAQ0A"
          "AAzCMKQjHRvP00lYU70uFgAWYAEWYAEWYAEGLMACLMACLMACDFiABViABViABViA"
          "AQuwAAuwAAuwAAMWYAEWYAEWYAEGLMACLMACLMACLMCABViABViABViAAQuwAAuw"
          "AAuwAAMWYAEWYAEWYAEWYMACLMACLMACLMCABViABViABViABRiwAAuwAAuwAAsw"
          "YAEWYAEWYAEWYMACLMACLMACLMACDFiABViABViABRiwAAuwAAuwAAswYAEWYAEW"
          "YAEWYAEGLMACLMACLMACDFiABViABViABViAAQuwAAuwAAuwAAMWYAEWYAEWYAEG"
          "LMACLMACLMACLMCABViABViABViAAQuwAAuwAAuwAAMWYAEWYAEWYAEWYMACLMAC"
          "LMACLMCABViABViABViABRiwAAuwAAuwAAswYAEWYAEWYAEWYMACLMACLMACLMAC"
          "DFiABViABViABRiwAAuwAAuwAAswYAEWYF1s7joNMNzJnMIAAAAASUVORK5CYII="));
      const char *image_attrs[] = {"src", "#width", "width", "50%", nullptr};
      // Room below: the picture must stay on this screen.
      parse_reset_page_buffer(&parsed);
      parsed.screen = reading_screen;
      parsed.pen.x = text.margin.left;
      parsed.pen.y = text.margin.top + text.GetHeight();
      parsed.linebegan = false;
      xml::book::start(&parsed, "img", image_attrs);
      bool found_width = false;
      for (int i = 0; i + 3 < parsed.buflen; ++i) {
        if (parsed.buf[i] == TEXT_IMAGE_PLAN) {
          found_width = true;
          test::ExpectEq("image percentage uses current content width",
                         PlannedImageWidth(parsed.buf + i),
                         (width - text.margin.left - text.margin.right) / 2);
        }
      }
      test::ExpectTrue("image is planned at its authored width", found_width);
    }
  }
  // Physical heights minus the established full/compact HUD+guard margins.
  const int last_baseline[3][2] = {{356, 292}, {292, 356}, {232, 210}};
  for (unsigned char orientation : {0, 1, 2}) {
    for (int reading_screen = 0; reading_screen < 2; ++reading_screen) {
      for (bool at_bottom : {false, true}) {
        Text text;
        text.display.width = 240;
        BookContext ctx;
        ctx.text = &text;
        ctx.orientation = &orientation;
        Book book(ctx);
        parsedata_t parsed;
        parse_init(&parsed);
        parsed.ts = &text;
        parsed.book = &book;
        parsed.screen = reading_screen;
        parsed.pen.y = last_baseline[orientation][reading_screen] -
                       (at_bottom ? 30 : 60);
        parse_append_page_byte(&parsed, 'x');
        const auto callbacks = plain_parser::MakeContinueCallbacks();
        test::ExpectEq("plain H1 uses actual space for following text",
            callbacks.apply_heading_keep_with_next(&parsed, 1, 0), at_bottom);
        test::ExpectEq("plain H1 advances only at the actual screen bottom",
            parsed.screen, at_bottom ? 1 - reading_screen : reading_screen);
      }
    }
  }
}

void TestInlineImageCacheRetainsDistinctDimensions() {
  const char *folder = getenv("TEST_IMAGE_VIEWER_DIR");
  test::ExpectTrue("cache test image fixture directory", folder != nullptr);
  for (int changed_dimension = 0; changed_dimension < 2; ++changed_dimension) {
    const std::string source_path = std::string(folder) + "/images.epub";
    std::string copy_template = std::string(folder) + "/cache-variants-XXXXXX";
    std::vector<char> copy_name(copy_template.begin(), copy_template.end());
    copy_name.push_back('\0');
    const int fd = mkstemp(copy_name.data());
    test::ExpectTrue("create isolated image cache archive", fd >= 0);
    FILE *copy = fdopen(fd, "wb");
    FILE *source = fopen(source_path.c_str(), "rb");
    test::ExpectTrue("open archive copy streams", copy != nullptr && source != nullptr);
    char chunk[4096];
    size_t count;
    while ((count = fread(chunk, 1, sizeof(chunk), source)))
      test::ExpectEq("copy archive fixture bytes", fwrite(chunk, 1, count, copy), count);
    test::ExpectEq("read complete image cache archive fixture", ferror(source), 0);
    test::ExpectEq("close image cache archive source", fclose(source), 0);
    test::ExpectEq("finish isolated image cache archive", fclose(copy), 0);

    unsigned char orientation = 2;
    Text text;
    text.capture_rendered_text = true;
    text.landscape = true;
    text.display.width = 400;
    text.display.height = 400;
    BookContext ctx;
    ctx.text = &text;
    ctx.orientation = &orientation;
    Book book(ctx);
    book.SetFolderName(folder);
    const std::string copied_path = copy_name.data();
    book.SetFileName(copied_path.substr(copied_path.find_last_of('/') + 1).c_str());
    book.format = FORMAT_EPUB;
    const u16 image = book.RegisterInlineImage("OEBPS/tiny.png");
    std::vector<u16> screen(400 * 400, 0xffff);
    text.screentop = text.screenbottom = screen.data();
    text.SetScreen(screen.data());
    auto draw = [&](int width, int height) {
      std::fill(screen.begin(), screen.end(), 0xffff);
      text.SetPen(10, 40);
      InlineImageLayoutPlan plan{};
      plan.mode = INLINE_IMAGE_LAYOUT_INLINE;
      plan.draw_width = width;
      plan.draw_height = height;
      InlineImageDrawBounds bounds{};
      test::ExpectTrue("draw retained inline image variant",
          book.DrawInlineImage(&text, image, &plan, 0, 0, &bounds));
      test::ExpectTrue("cached variant keeps requested dimensions",
          bounds.x1 - bounds.x0 == width && bounds.y1 - bounds.y0 == height);
      for (int y = bounds.y0; y < bounds.y1; ++y)
        for (int x = bounds.x0; x < bounds.x1; ++x)
          test::ExpectEq("cached variant retains original red pixels", screen[y * 400 + x], (u16)0xf800);
    };
    draw(40, 20);
    draw(changed_dimension == 0 ? 296 : 40, changed_dimension == 0 ? 20 : 30);
    test::ExpectEq("remove only isolated image cache archive", remove(copied_path.c_str()), 0);
    // Removing a pathname does not invalidate a retained ZIP descriptor.
    // Fail the real storage boundary so a cache miss cannot silently reload.
    reject_zip_reads = true;
    draw(40, 20);
    reject_zip_reads = false;
  }
}

std::vector<std::string> CacheFiles(const std::string &folder);

void TestRepeatedImageWidthsRemainPerOccurrence() {
  const char *folder = getenv("TEST_IMAGE_VIEWER_DIR");
  test::ExpectTrue("image width fixture directory", folder != nullptr);
  const std::string cache = std::string(folder) + "/width-cache";
  test::ExpectEq("create image width cache directory", mkdir(cache.c_str(), 0700), 0);
  epub_page_cache::SetCacheDirForTest(cache.c_str());
  const char *names[] = {"widths-authored-first.epub", "widths-natural-first.epub"};
  // The original is 240x60; the 240px reading panel has 12px side margins.
  // No-width occurrences fill its 216px content area, independently of siblings.
  const int widths[][3] = {{80, 216, 120}, {216, 80, 216}};
  const int heights[][3] = {{20, 54, 30}, {54, 20, 54}};
  for (int variant = 0; variant < 2; ++variant) {
    Text text;
    text.capture_rendered_text = true;
    text.display.width = 240;
    text.display.height = 400;
    std::vector<u16> left(400 * 400), right(400 * 400);
    text.screentop = left.data();
    text.screenbottom = right.data();
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    book.SetFolderName(folder);
    book.SetFileName(names[variant]);
    for (int reopen = 0; reopen < 2; ++reopen) {
      book.format = FORMAT_EPUB;
      test::ExpectEq("open repeated image widths EPUB", book_parser::Open(&book), 0);
      test::ExpectEq("three image occurrences fit on one page", book.GetPageCount(), 1);
      test::ExpectTrue("opening saved the image width pages",
                       !CacheFiles(cache).empty());
      Page *page = book.GetPage(0);
      page->Draw(&text);
      int occurrence = 0;
      for (const auto &entry : page->GetRenderedSelectables()) {
        if (entry.kind != Page::IMAGE)
          continue;
        test::ExpectTrue("image occurrence count is bounded", occurrence < 3);
        test::ExpectEq("rendered image keeps its own width",
                       entry.bounds.x1 - entry.bounds.x0, widths[variant][occurrence]);
        test::ExpectEq("rendered image preserves 4:1 aspect ratio",
                       entry.bounds.y1 - entry.bounds.y0, heights[variant][occurrence]);
        const std::vector<u16> &screen = entry.screen_index == 0 ? left : right;
        for (int y = entry.bounds.y0; y < entry.bounds.y1; ++y)
          for (int x = entry.bounds.x0; x < entry.bounds.x1; ++x)
            test::ExpectEq("image bounds contain decoded red pixels", screen[y * 400 + x], 0xf800);
        ++occurrence;
      }
      test::ExpectEq("all repeated image occurrences render", occurrence, 3);
      book.Close();
    }
  }
  epub_page_cache::SetCacheDirForTest(nullptr);
}

void TestImageResourcesAcrossBookFormats() {
  const char *folder = getenv("TEST_IMAGE_VIEWER_DIR");
  test::ExpectTrue("image fixture directory", folder != nullptr);
  const std::string cache = std::string(folder) + "/cache";
  mkdir(cache.c_str(), 0700);
  mobi_page_cache::SetCacheDirForTest(cache.c_str());
  fb2_page_cache::SetCacheDirForTest(cache.c_str());
  epub_page_cache::SetCacheDirForTest(cache.c_str());
  {
    Text text;BookContext ctx;ctx.text=&text;Book book(ctx);
    const std::string path=std::string(folder)+"/oversized-image.base64";
    FILE *fp=fopen(path.c_str(),"rb");test::ExpectTrue("large image fixture exists",fp!=nullptr);
    std::string encoded;char chunk[4096];size_t n;
    while((n=fread(chunk,1,sizeof(chunk),fp))) encoded.append(chunk,n);
    fclose(fp);
    test::ExpectTrue("compressed large image fits resource limit",book.StoreFb2InlineImage("huge",encoded));
    const u16 image=book.RegisterInlineImage("fb2:huge");
    std::vector<u16> screen(400*400,0xffff);
    text.screentop=text.screenbottom=screen.data();text.SetScreen(screen.data());text.SetPen(0,30);
    InlineImageLayoutPlan plan{};plan.draw_width=20;plan.draw_height=20;
    InlineImageDrawBounds bounds{1,1,2,2};
    test::ExpectFalse("inline decode rejects excessive memory without drawing",
        book.DrawInlineImage(&text,image,&plan,0,0,&bounds));
    test::ExpectTrue("failed inline image leaves the framebuffer intact",
        std::all_of(screen.begin(),screen.end(),[](u16 p){return p==0xffff;}));
    test::ExpectTrue("failed inline image has no selectable geometry",
        bounds.x0==0 && bounds.y0==0 && bounds.x1==0 && bounds.y1==0);
  }
#ifdef IMAGE_TEST_WRAP_MALLOC
  {
    Text text; text.capture_rendered_text=true;
    text.display.width=240;text.display.height=400;
    BookContext ctx;ctx.text=&text;Book book(ctx);
    book.SetFolderName(folder);book.SetFileName("images.epub");book.format=FORMAT_EPUB;
    const u16 id=book.RegisterInlineImage("OEBPS/tiny.png");
    image_memory::Bytes source;
    test::ExpectTrue("read EPUB source before failure",book.ReadInlineImageSource(id,&source));
    // Metadata probing and the full read allocate exactly this resource size.
    // Only the first allocation fails: PAGE mode must recover via full decode.
    fail_image_allocation=source.size();
    std::vector<u16> screen(400*400,0xffff);
    text.screentop=text.screenbottom=screen.data();text.SetScreen(screen.data());
    InlineImageLayoutPlan plan{};plan.mode=INLINE_IMAGE_LAYOUT_PAGE;
    InlineImageDrawBounds bounds{};
    test::ExpectTrue("PAGE image recovers from failed metadata allocation",
        book.DrawInlineImage(&text,id,&plan,0,0,&bounds));
    test::ExpectEq("metadata allocation failure was exercised",fail_image_allocation,(size_t)0);
    test::ExpectTrue("recovered image has visible bounds",bounds.x1>bounds.x0 && bounds.y1>bounds.y0);
    test::ExpectTrue("recovered image draws original red pixels",
        std::find(screen.begin(),screen.end(),(u16)0xf800)!=screen.end());
  }
#endif
  for (const char *name : {"images.epub", "images.mobi", "images.fb2"}) {
    Text text; BookContext ctx; ctx.text = &text;
    text.display.width = 240;
    Book book(ctx); book.SetFolderName(folder); book.SetFileName(name);
    if (std::string(name) == "images.epub") book.format = FORMAT_EPUB;
    test::ExpectEq(name, book_parser::Open(&book), 0);
    const int pages = book.GetPageCount(), position = book.GetPosition();
    test::ExpectTrue("image book spans pages", pages > 1);
    test::ExpectTrue("format registers all original resources", book.GetInlineImageCount() >= 3);
    bool found_detail = false;
    for (u16 id = 0; id < book.GetInlineImageCount(); ++id) {
      image_memory::Bytes bytes;
      test::ExpectTrue("format reads original image", book.ReadInlineImageSource(id,&bytes));
      if (bytes.size() > 24 && bytes[0] == 0x89 && bytes[16] == 0 && bytes[17] == 0 &&
          bytes[18] == 4 && bytes[19] == 0) found_detail = true;
    }
    test::ExpectTrue("1024px detail never replaced by page thumbnail", found_detail);
    test::ExpectEq("resource reading preserves page count",book.GetPageCount(),pages);
    test::ExpectEq("resource reading preserves position",book.GetPosition(),position);
    book.Close();
    test::ExpectEq("book close releases image resources",book.GetInlineImageCount(),0);
    // Exercise warm EPUB/MOBI cache reconstruction as well as a cold parse.
    if (std::string(name) == "images.epub") book.format = FORMAT_EPUB;
    test::ExpectEq("image book reopens", book_parser::Open(&book),0);
    test::ExpectEq("image book reopens at identical layout",book.GetPageCount(),pages);
    test::ExpectTrue("cache retains image resource mapping",book.GetInlineImageCount() >= 3);
    for (u16 id = 0; id < book.GetInlineImageCount(); ++id) {
      image_memory::Bytes bytes;
      test::ExpectTrue("reopened image resolves original",book.ReadInlineImageSource(id,&bytes));
    }
    book.Close();
  }
}

void TestImagePagesDoNotCoverText() {
  const char *folder = getenv("TEST_IMAGE_VIEWER_DIR");
  test::ExpectTrue("overlap fixture directory", folder != nullptr);
  unsigned overlaps = 0;
  for (unsigned char orientation : {0, 1, 2}) {
    for (int font_size : {12, 16}) {
      const std::string cache = std::string(folder) + "/overlap-" +
          std::to_string(orientation) + "-" + std::to_string(font_size);
      mkdir(cache.c_str(), 0700);
      epub_page_cache::SetCacheDirForTest(cache.c_str());
      mobi_page_cache::SetCacheDirForTest(cache.c_str());
  fb2_page_cache::SetCacheDirForTest(cache.c_str());
      for (const char *name : {"page-image-after-text.fb2", "images.fb2", "images.epub", "images.mobi",
                               "icon-list.epub", "line-then-picture.epub"}) {
        Text text;
        text.capture_rendered_text = true;
        text.landscape = orientation == 2;
        text.display.width = orientation == 2 ? 400 : 240;
        text.display.height = 400;
        text.SetPixelSize(font_size);
        std::vector<u16> left(400 * 400), right(400 * 400);
        text.screentop = left.data();
        text.screenbottom = right.data();
        BookContext ctx;
        ctx.text = &text;
        ctx.orientation = &orientation;
        Book book(ctx);
        book.SetFolderName(folder);
        book.SetFileName(name);
        for (int pass = 0; pass < 2; ++pass) {
          book.format = app_flow_utils::DetectBookFormat(name);
          const int open_result = book_parser::Open(&book);
          if (open_result != 0)
            fprintf(stderr, "open %s orientation=%u font=%d pass=%d rc=%d\n",
                name, orientation, font_size, pass, open_result);
          test::ExpectEq("overlap book opens", open_result, 0);
          unsigned images = 0, glyphs = 0;
          for (u16 page = 0; page < book.GetPageCount(); ++page) {
            text.rendered_glyphs.clear();
            Page *current = book.GetPage(page);
            current->Draw(&text);
            glyphs += text.rendered_glyphs.size();
            for (const auto &entry : current->GetRenderedSelectables()) {
              if (entry.kind != Page::IMAGE) continue;
              const bool physical_left =
                  (orientation != 1) == (entry.screen_index == 0);
              const int screen_width = text.LogicalWidthFor(physical_left);
              // PAGE images can use the full screen, beyond the text margins.
              // Inline and band spacing have their own integration cases.
              if (entry.bounds.x0 >= text.margin.left &&
                  entry.bounds.x1 <= screen_width - text.margin.right &&
                  entry.bounds.y0 >= text.margin.top)
                continue;
              ++images;
              u16 *screen = ((orientation != 1) == (entry.screen_index == 0))
                  ? text.screentop : text.screenbottom;
              for (const auto &glyph : text.rendered_glyphs) {
                if (glyph.screen != screen || glyph.codepoint <= 32) continue;
                const bool intersects =
                    glyph.x < entry.bounds.x1 &&
                    glyph.x + glyph.width > entry.bounds.x0 &&
                    glyph.y - glyph.height < entry.bounds.y1 &&
                    glyph.y > entry.bounds.y0;
                if (intersects && overlaps < 5) {
                  fprintf(stderr, "overlap %s orientation=%u font=%d pass=%d page=%u screen=%d glyph=%u at=%d,%d image=%d,%d..%d,%d\n",
                      name, orientation, font_size, pass, page,
                      entry.screen_index, glyph.codepoint, glyph.x, glyph.y,
                      entry.bounds.x0, entry.bounds.y0,
                      entry.bounds.x1, entry.bounds.y1);
                }
                if (intersects) ++overlaps;
              }
            }
          }
          if (std::string(name).find(".fb2") != std::string::npos && images == 0)
            fprintf(stderr, "no full-page images %s orientation=%u font=%d pass=%d\n",
                name, orientation, font_size, pass);
          if (std::string(name).find(".fb2") != std::string::npos)
            test::ExpectGt("overlap check renders full-page FB2 images", images, 0);
          test::ExpectGt("overlap check renders prose", glyphs, 100);
          book.Close();
        }
      }
    }
  }
  test::ExpectEqU("full-page images never cover drawn text", overlaps, 0);
  epub_page_cache::SetCacheDirForTest(nullptr);
  mobi_page_cache::SetCacheDirForTest(nullptr);
  fb2_page_cache::SetCacheDirForTest(nullptr);
}

void TestDisableEbookImages() {
  struct Reporter : IStatusReporter {
    void PrintStatus(const char *) override {}
    void PrintStatus(std::string) override {}
  } reporter;
  const char *folder=getenv("TEST_IMAGE_VIEWER_DIR");
  test::ExpectTrue("image fixture directory",folder!=nullptr);
  const std::string cache=std::string(folder)+"/disabled-image-cache";
  mkdir(cache.c_str(),0700);
  epub_page_cache::SetCacheDirForTest(cache.c_str());
  mobi_page_cache::SetCacheDirForTest(cache.c_str());
  fb2_page_cache::SetCacheDirForTest(cache.c_str());
  for (const char *name : {"images.epub","images.mobi","images.fb2"}) {
    bool disabled=false;
    Text text; text.display.width=240;
    BookContext ctx;ctx.text=&text;ctx.disable_ebook_images=&disabled;
    ctx.status_reporter=&reporter;
    Book book(ctx);book.SetFolderName(folder);book.SetFileName(name);
    const bool epub=std::string(name)=="images.epub";
    const bool mobi=std::string(name)=="images.mobi";
    int enabled_pages=0,disabled_pages=0;
    // Change the live preference BEFORE closing: deferred saves must still use
    // the mode that produced these pages. Both modes must remain cacheable.
    for (int pass=0;pass<4;++pass) {
      const bool off=(pass%2)!=0;
      printf("Image toggle: %s mode=%s pass=%d\n",name,off?"disabled":"enabled",pass);
      if(epub) book.format=FORMAT_EPUB;
      const size_t files=CacheFiles(cache).size();
      test::ExpectEq("open image toggle book",book_parser::Open(&book),0);
      test::ExpectTrue("surrounding text survives image toggle",
          BookText(&book).find("Continuity")!=std::string::npos);
      if(off) {
        test::ExpectEq("disabled book registers no image resources",book.GetInlineImageCount(),0);
        ExpectSearch(&book,"linked text after image");
        test::ExpectTrue("FB2 binary payload never leaks into book text",
            BookText(&book).find("iVBORw0KGgo")==std::string::npos);
        if(pass==1) disabled_pages=book.GetPageCount();
        else test::ExpectEq("disabled layout survives warm cache",book.GetPageCount(),disabled_pages);
        test::ExpectTrue("disabled images reserve fewer pages",book.GetPageCount()<enabled_pages);
        if(!epub && !mobi) {
          const u16 id=book.RegisterInlineImage("fb2:tiny.png");
          image_memory::Bytes bytes;
          test::ExpectFalse("disabled FB2 does not retain decoded binary resources",
              book.ReadInlineImageSource(id,&bytes));
        }
      } else {
        test::ExpectTrue("enabled images remain selectable resources",book.GetInlineImageCount()>=3);
        if(pass==0) enabled_pages=book.GetPageCount();
        else test::ExpectEq("re-enabling restores original layout",book.GetPageCount(),enabled_pages);
      }
      // A rewrite would leave the previous generation beside the cache.
      if(pass>=2 && (epub||mobi))
        test::ExpectEq("both image modes reuse their own warm cache",
            CacheFiles(cache).size(),files);
      disabled=!disabled;
      book.Close();
    }
  }
}

void TestOdtSearch() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(getenv("TEST_CBZ_READING_DIR"));
  book.SetFileName("search.odt");
  test::ExpectEq("real ODT dispatch opens", book_parser::Open(&book), 0);
  ExpectSearch(&book, "tiny ODT fixture");
  ExpectSearch(&book, "café año");
  ExpectSearch(&book, "ano", false);
  book.Close();
}

int PageContaining(Book *book, const char *phrase) {
  for (int p = 0; p < book->GetPageCount(); ++p) {
    const std::vector<std::string> lines =
        page_text_extract_utils::ExtractTextLinesFromPage(book->GetPage(p));
    std::string joined;
    for (size_t i = 0; i < lines.size(); ++i)
      joined += lines[i] + ' ';
    if (joined.find(phrase) != std::string::npos)
      return p;
  }
  return -1;
}


// Page tokens flattened for style/link/image assertions: the text of every page
// with, per character, the active style bits and the open link id.
struct FlatBook {
  std::string text;
  std::vector<unsigned char> flags; // 1 bold, 2 italic, 4 underline, 8 strike, 16 sup, 32 sub
  std::vector<u16> link;
  std::vector<u16> images;
  std::vector<int> page_of_char;
};

FlatBook FlattenBook(Book *book) {
  FlatBook out;
  unsigned char flags = 0;
  u16 link = 0;
  for (int pg = 0; pg < book->GetPageCount(); ++pg) {
    // Pages render independently: a style must be restored at the page start.
    flags = 0;
    link = 0;
    Page *page = book->GetPage(pg);
    const u32 *buf = page->GetBuffer();
    const int len = page->GetLength();
    for (int i = 0; i < len; ++i) {
      const u32 c = buf[i];
      switch (c) {
      case TEXT_BOLD_ON: flags |= 1; continue;
      case TEXT_BOLD_OFF: flags &= (unsigned char)~1; continue;
      case TEXT_ITALIC_ON: flags |= 2; continue;
      case TEXT_ITALIC_OFF: flags &= (unsigned char)~2; continue;
      case TEXT_UNDERLINE_ON: flags |= 4; continue;
      case TEXT_UNDERLINE_OFF: flags &= (unsigned char)~4; continue;
      case TEXT_STRIKETHROUGH_ON: flags |= 8; continue;
      case TEXT_STRIKETHROUGH_OFF: flags &= (unsigned char)~8; continue;
      case TEXT_SUPERSCRIPT_ON: flags |= 16; continue;
      case TEXT_SUPERSCRIPT_OFF: flags &= (unsigned char)~16; continue;
      case TEXT_SUBSCRIPT_ON: flags |= 32; continue;
      case TEXT_SUBSCRIPT_OFF: flags &= (unsigned char)~32; continue;
      case TEXT_LINK_START: link = (i + 1 < len) ? (u16)buf[++i] : 0; continue;
      case TEXT_LINK_END: link = 0; continue;
      case TEXT_IMAGE: if (i + 1 < len) out.images.push_back((u16)buf[++i]); continue;
      case TEXT_IMAGE_PLAN: i += 3; continue;
      case TEXT_UNDERLINE_STYLE:
      case TEXT_FONT_SIZE: case TEXT_COLOR: case TEXT_BG_COLOR: ++i; continue;
      default: break;
      }
      if (c < 32 || c >= 0x110000) continue;
      out.text.push_back(c < 128 ? (char)c : '?');
      out.flags.push_back(flags);
      out.link.push_back(link);
      out.page_of_char.push_back(pg);
    }
  }
  return out;
}

// Style bits of the first character of `word`, or -1 when the word is absent.
int StyleOf(const FlatBook &flat, const char *word) {
  const size_t at = flat.text.find(word);
  return at == std::string::npos ? -1 : (int)flat.flags[at];
}

int LinkOf(const FlatBook &flat, const char *word) {
  const size_t at = flat.text.find(word);
  return at == std::string::npos ? -1 : (int)flat.link[at];
}

int PageOfText(const FlatBook &flat, const char *word) {
  const size_t at = flat.text.find(word);
  return at == std::string::npos ? -1 : flat.page_of_char[at];
}

int OpenDocx(Book *book, const char *name) {
  book->Close();
  book->SetFolderName(getenv("TEST_DOCX_READING_DIR"));
  book->SetFileName(name);
  book->format = FORMAT_UNDEF;
  return book_parser::Open(book);
}

// DOCX through the shared preparation: the same pages as the synchronous
// open, but over many steps, cancellable, with a progress denominator.
void TestDocxPreparation() {
  const std::string folder = getenv("TEST_DOCX_READING_DIR");
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book sync_book(ctx);
  test::ExpectEq("sync DOCX opens", OpenDocx(&sync_book, "long.docx"), 0);

  Book book(ctx);
  book.SetFolderName(folder.c_str());
  book.SetFileName("long.docx");
  ReflowPreparation prep;
  test::ExpectTrue("DOCX preparation begins",
                   prep.Begin(&book, folder + "/long.docx", 512 * 1024));
  int steps = 0;
  unsigned max_progress = 0, total = 0;
  ReflowPreparation::Result r;
  do {
    r = prep.Step();
    ++steps;
    if (prep.Progress() > max_progress)
      max_progress = prep.Progress();
    if (prep.Total())
      total = prep.Total();
  } while (r == ReflowPreparation::Pending && steps < 100000);
  test::ExpectTrue("DOCX preparation completes", r == ReflowPreparation::Complete);
  test::ExpectTrue("DOCX preparation yields between chunks", steps > 8);
  test::ExpectTrue("DOCX preparation reports byte progress",
                   total > 0 && max_progress > 0 && max_progress <= total);
  test::ExpectTrue("DOCX preparation has no cache to fail",
                   !prep.PersistenceFailed());
  test::ExpectEq("DOCX preparation page count equals sync open",
                 book.GetPageCount(), sync_book.GetPageCount());
  test::ExpectTrue("DOCX preparation text equals sync open",
                   BookText(&book) == BookText(&sync_book));

  Book cancelled(ctx);
  cancelled.SetFolderName(folder.c_str());
  cancelled.SetFileName("long.docx");
  ReflowPreparation again;
  test::ExpectTrue("second DOCX preparation begins",
                   again.Begin(&cancelled, folder + "/long.docx", 512 * 1024));
  for (int i = 0; i < 6 && again.Step() == ReflowPreparation::Pending; ++i) {
  }
  again.Cancel();
  test::ExpectTrue("cancelled DOCX preparation reports Cancelled",
                   again.GetResult() == ReflowPreparation::Cancelled);
  test::ExpectEq("cancelled DOCX preparation closes the book",
                 cancelled.GetPageCount(), 0);

  Book bad(ctx);
  bad.SetFolderName(folder.c_str());
  bad.SetFileName("corrupt.docx");
  ReflowPreparation broken;
  ReflowPreparation::Result br = ReflowPreparation::Pending;
  if (broken.Begin(&bad, folder + "/corrupt.docx", 512 * 1024))
    for (int i = 0; i < 100000 && br == ReflowPreparation::Pending; ++i)
      br = broken.Step();
  else
    br = broken.GetResult();
  test::ExpectTrue("corrupt DOCX preparation fails",
                   br == ReflowPreparation::Failed);
  test::ExpectTrue("corrupt DOCX preparation names the error",
                   std::string(broken.Label()) == "error: corrupt or empty book");
}

void TestDocxReading() {
  test::ExpectTrue("DOCX fixture directory exists", getenv("TEST_DOCX_READING_DIR") != nullptr);
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);

  test::ExpectEq("real DOCX dispatch opens", OpenDocx(&book, "basic.docx"), 0);
  const std::string all = BookText(&book);
  const char *kept[] = {"Plain with bold and italic", "after tab", "wrapped", "Bullet item",
                        "Cell A1", "Cell B1", "Cell A2", "Cell B2", "Kept inserted",
                        "link text", "café año 日本語 & entity", "Final paragraph.", "Doc Title"};
  for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); ++i)
    test::ExpectStrContains(kept[i], all.c_str(), kept[i]);
  const char *dropped[] = {"DELETEDTEXT", "DRAWINGTEXT", "MATHTEXT", "PAGE", "<w:", "xml:space"};
  for (size_t i = 0; i < sizeof(dropped) / sizeof(dropped[0]); ++i)
    test::ExpectTrue(dropped[i], all.find(dropped[i]) == std::string::npos);
  test::ExpectTrue("DOCX bullet prefix", all.find("- Bullet item") != std::string::npos);
  ExpectSearch(&book, "café año");

  const int before = PageContaining(&book, "Before break");
  const int after = PageContaining(&book, "After break");
  test::ExpectTrue("page break text present", before >= 0 && after >= 0);
  test::ExpectTrue("w:br type=page starts a new page", after > before);

  struct Expected { const char *title; int level; };
  const Expected expected[] = {{"Doc Title", 0}, {"Chapter One", 0}, {"Section Two", 1},
                               {"Derived Heading", 1}, {"Chapitre Trois", 0}, {"Direct Outline", 2}};
  const std::vector<ChapterEntry> &chapters = book.GetChapters();
  test::ExpectEq("DOCX chapter count (localized ids, basedOn, outlineLvl)",
                 (int)chapters.size(), 6);
  for (size_t i = 0; i < chapters.size() && i < 6; ++i) {
    test::ExpectStrEq("DOCX chapter title", chapters[i].title.c_str(), expected[i].title);
    test::ExpectEq("DOCX chapter level", chapters[i].level, expected[i].level);
  }
  test::ExpectTrue("DOCX later heading lands after the page break",
                   (int)chapters[2].page >= after);
  book.Close();

  for (const char *name : {"basic.docm", "basic.dotx", "basic.DOTM"}) {
    book.Close();
    test::ExpectEq(name, OpenDocx(&book, name), 0);
    test::ExpectTrue("macro and template files read as documents",
                     BookText(&book).find("Final paragraph.") != std::string::npos);
  }

  test::ExpectEq("DOCX without styles.xml opens", OpenDocx(&book, "nostyles.docx"), 0);
  test::ExpectEq("literal Heading1/Heading2 ids become chapters", (int)book.GetChapters().size(), 2);
  test::ExpectStrEq("literal heading title", book.GetChapters()[1].title.c_str(), "Heading Two");
  test::ExpectEq("literal Heading2 level", book.GetChapters()[1].level, 1);

  // Streaming: a 3000-paragraph body spans many expat chunks and pages.
  test::ExpectEq("long DOCX opens", OpenDocx(&book, "long.docx"), 0);
  test::ExpectGt("long DOCX paginates", book.GetPageCount(), 10);
  test::ExpectEq("long DOCX headings", (int)book.GetChapters().size(), 6);
  test::ExpectTrue("long DOCX keeps the final paragraph",
                   PageContaining(&book, "Paragraph 2999 marker") >= 0);
  test::ExpectTrue("long DOCX keeps a chunk-boundary paragraph",
                   PageContaining(&book, "Paragraph 1500 marker") >= 0);

  // Failure modes return a clean book error and leave nothing behind.
  const char *bad[] = {"nodocument.docx", "corrupt.docx", "malformed.docx", "huge.docx",
                       "missing.docx"};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    test::ExpectEq(bad[i], OpenDocx(&book, bad[i]), (int)BOOK_ERR_CORRUPT);
    test::ExpectEq("failed DOCX leaves no chapters", (int)book.GetChapters().size(), 0);
  }
  test::ExpectEq("DOCX reopens after failures", OpenDocx(&book, "basic.docx"), 0);
  test::ExpectEq("DOCX recovered chapters", (int)book.GetChapters().size(), 6);

  book.Close();
  rejected_nothrow_allocations = 0;
  reject_nothrow_allocations = true;
  const int rc = OpenDocx(&book, "basic.docx");
  reject_nothrow_allocations = false;
  test::ExpectEq("DOCX state allocation failure propagates", rc, XML_ERROR_NO_MEMORY);
  test::ExpectEq("DOCX allocation failure creates no pages", book.GetPageCount(), 0);
  test::ExpectEq("DOCX reopens after allocation failure", OpenDocx(&book, "basic.docx"), 0);
  book.Close();
}


// Text after a style change continues on the same line: a line may only end
// where the next word would not have fitted.
// The image viewer reads DOCX pictures the way it reads the other formats'.
void TestDocxImageSource() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectEq("picture DOCX opens", OpenDocx(&book, "sizes.docx"), 0);
  test::ExpectTrue("DOCX registers its picture", book.GetInlineImageCount() > 0);
  image_memory::Bytes bytes;
  test::ExpectTrue("DOCX picture can be read",
                   book.ReadInlineImageSource(0, &bytes) && bytes.size() > 8);
}

void TestDocxWrapsAfterStyleChange() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectEq("midline DOCX opens", OpenDocx(&book, "midline.docx"), 0);
  const size_t columns =
      (size_t)(text.display.width - text.margin.left - text.margin.right) /
      text.GetAdvance('a');
  int wrapped = 0, early = 0, overflowing = 0, indented = 0;
  bool last_break_kept = false;
  for (int pg = 0; pg < book.GetPageCount(); ++pg) {
    Page *page = book.GetPage(pg);
    std::vector<std::string> lines(1);
    for (int i = 0; i < page->GetLength(); ++i) {
      const u32 c = page->GetBuffer()[i];
      if (c == TEXT_SCREEN_BREAK) // the screen's edge ends a run of lines
        lines.insert(lines.end(), 2, std::string());
      else if (c == '\n')
        lines.push_back(std::string());
      else if (c >= 32 && c < 128)
        lines.back().push_back((char)c);
    }
    for (size_t i = 0; i < lines.size(); ++i) {
      const std::string &line = lines[i];
      const size_t end = line.find_last_not_of(' ');
      if (end == std::string::npos)
        continue;
      overflowing += end + 1 > columns;
      indented += line[0] == ' ';
      if (i + 1 >= lines.size() || lines[i + 1].empty())
        continue;
      ++wrapped;
      const std::string &next = lines[i + 1];
      if (line == "LAST LINE") {
        last_break_kept = next == "AFTER BREAK";
        continue;
      }
      // As for EPUB, "tail-end" moves as a whole.
      const size_t word = next.find(' ');
      const size_t word_len = word == std::string::npos ? next.size() : word;
      // Flow text drops the space it breaks at (it still needs its column) and,
      // as for EPUB, a word may not end right on the margin.
      const bool needs_space = line[line.size() - 1] != ' ' &&
                               line[line.size() - 1] != '-';
      early += line.size() + needs_space + word_len < columns;
    }
  }
  test::ExpectTrue("line break in the last paragraph is kept", last_break_kept);
  test::ExpectGt("midline DOCX wraps its paragraphs", wrapped, 60);
  test::ExpectEq("no line ends before it is full", early, 0);
  test::ExpectEq("no line passes the right margin", overflowing, 0);
  test::ExpectEq("no wrapped line starts with a space", indented, 0);
}

// One book opened and drawn with the real Page::Draw in a given orientation.
struct DrawnDoc {
  Text text;
  std::vector<u16> left, right;
  unsigned char orientation;
  BookContext ctx;
  std::unique_ptr<Book> book;
  std::vector<std::string> words; // what reached the screens, in order
  int past_right_edge, overlaps, images;
  std::vector<int> word_screen; // page * 2 + screen of each word
  std::vector<int> word_x;      // where each word starts
  struct Line {
    std::string text;
    int left, right, margin, edge, y, screen; // ink, and the room for it
  };
  std::vector<Line> lines;

  DrawnDoc(unsigned char orient, int font_size)
      : left(400 * 400), right(400 * 400), orientation(orient),
        past_right_edge(0), overlaps(0), images(0) {
    text.capture_rendered_text = true;
    text.landscape = orient == 2;
    text.display.width = orient == 2 ? 400 : 240;
    text.display.height = 400;
    text.SetPixelSize(font_size);
    text.screentop = left.data();
    text.screenbottom = right.data();
    ctx.text = &text;
    ctx.orientation = &orientation;
    book.reset(new Book(ctx));
  }

  // Draws every page; returns the open result.
  int Run(const char *folder_env, const char *name) {
    book->SetFolderName(getenv(folder_env));
    book->SetFileName(name);
    book->format = app_flow_utils::DetectBookFormat(name);
    const int rc = book_parser::Open(book.get());
    if (rc != 0)
      return rc;
    std::string word;
    for (int page = 0; page < book->GetPageCount(); ++page) {
      text.rendered_glyphs.clear();
      Page *current = book->GetPage(page);
      current->Draw(&text);
      for (const auto &entry : current->GetRenderedSelectables())
        images += entry.kind == Page::IMAGE;
      const Text::RenderedGlyph *prev = nullptr;
      for (const auto &g : text.rendered_glyphs) {
        const bool new_line = prev && (g.y != prev->y || g.screen != prev->screen);
        const bool on_left = g.screen == text.screentop;
        if (g.y > text.LogicalHeightFor(on_left))
          continue; // below the screen: not seen
        if (g.codepoint > 32 &&
            g.x + g.width > text.LogicalWidthFor(on_left) - text.margin.right)
          past_right_edge++;
        for (const Text::RenderedGlyph &o : text.rendered_glyphs) {
          if (&o == &g)
            break;
          if (g.codepoint > 32 && o.codepoint > 32 && o.y == g.y &&
              o.screen == g.screen && g.x < o.x + o.width && o.x < g.x + g.width) {
            overlaps++;
            break;
          }
        }
        if ((new_line || g.codepoint <= 32) && !word.empty()) {
          words.push_back(word);
          word.clear();
        }
        if (!prev || new_line) {
          Line line = {"", 10000, 0, (int)text.margin.left,
                       text.LogicalWidthFor(on_left) - (int)text.margin.right,
                       (int)g.y, page * 2 + (on_left ? 0 : 1)};
          lines.push_back(line);
        }
        lines.back().text.push_back(
            g.codepoint < 128 ? (char)g.codepoint : '?');
        if (g.codepoint > 32) {
          lines.back().left = std::min(lines.back().left, (int)g.x);
          lines.back().right =
              std::max(lines.back().right, (int)(g.x + g.width));
        }
        if (g.codepoint > 32 && word.empty()) {
          word_screen.push_back(page * 2 + (on_left ? 0 : 1));
          word_x.push_back(g.x);
        }
        if (g.codepoint > 32)
          word.push_back(g.codepoint < 128 ? (char)g.codepoint : '?');
        prev = &g;
      }
      if (!word.empty()) {
        words.push_back(word);
        word.clear();
      }
    }
    return 0;
  }

  std::string Joined() const {
    std::string out;
    for (const std::string &w : words)
      out += out.empty() ? w : " " + w;
    return out;
  }
};

// Word and ODT paragraphs, drawn: alignment, hyphenation and spacing.
struct LayoutRun {
  DrawnDoc d;
  int mode;
  bool hyphenate;
  unsigned char spacing;

  LayoutRun(int align_mode, bool hyph, unsigned char space,
            unsigned char orientation = 0)
      : d(orientation, 12), mode(align_mode), hyphenate(hyph), spacing(space) {
    d.ctx.text_align_mode = &mode;
    d.ctx.hyphenation = &hyphenate;
    d.ctx.paragraph_spacing = &spacing;
    d.book.reset(new Book(d.ctx));
  }

  // The lines of the paragraph starting "tag", up to the next "Qnn".
  std::vector<DrawnDoc::Line> Paragraph(const char *tag) const {
    std::vector<DrawnDoc::Line> out;
    for (const DrawnDoc::Line &line : d.lines) {
      const bool starts = line.text.find(tag) != std::string::npos;
      if (!out.empty() && !starts &&
          (line.text.find('Q') != std::string::npos ||
           line.text.find("Notes") == 0))
        break;
      if ((starts || !out.empty()) && line.right > 0)
        out.push_back(line);
    }
    return out;
  }

  // "left", "center", "right" or "justify", from where the ink falls.
  std::string Alignment(const char *tag) const {
    const std::vector<DrawnDoc::Line> lines = Paragraph(tag);
    if (lines.size() < 2)
      return "missing";
    int flush_left = 0, flush_right = 0, centred = 0;
    int spaced = 0, spaced_flush = 0; // lines with a gap to stretch
    for (size_t i = 0; i + 1 < lines.size(); ++i) {
      const DrawnDoc::Line &l = lines[i];
      const int before = l.left - l.margin, after = l.edge - l.right;
      flush_left += before <= 2;
      flush_right += after <= 7; // the layout's right guard
      centred += before > 2 && std::abs(before - after) <= 10;
      const size_t last = l.text.find_last_not_of(' ');
      if (l.text.find(' ') < last) {
        ++spaced;
        spaced_flush += after <= 7;
      }
    }
    const int n = (int)lines.size() - 1;
    if (flush_left == n && spaced > 0 && spaced_flush == spaced)
      return "justify";
    if (flush_left == n)
      return "left";
    if (flush_right == n)
      return "right";
    return centred * 3 >= n * 2 ? "center" : "mixed";
  }

  int Hyphens(const char *tag) const {
    int n = 0;
    for (const DrawnDoc::Line &l : Paragraph(tag))
      n += !l.text.empty() && l.text[l.text.size() - 1] == '-';
    return n;
  }
};

// Host tests read the patterns where the console's SD card has them. Removed
// again, with the folders this made, when the test ends.
struct TestHyphenationPatterns {
  TestHyphenationPatterns() : made(mkdir("sdmc:", 0700) == 0) {
    mkdir("sdmc:/3ds", 0700);
    mkdir("sdmc:/3ds/3dslibris", 0700);
    mkdir("sdmc:/3ds/3dslibris/hyph", 0700);
    std::ifstream in("sdmc/3ds/3dslibris/hyph/es.hyb", std::ios::binary);
    if (!in)
      in.open("../sdmc/3ds/3dslibris/hyph/es.hyb", std::ios::binary);
    test::ExpectTrue("Spanish patterns found", (bool)in);
    std::ofstream out("sdmc:/3ds/3dslibris/hyph/es.hyb", std::ios::binary);
    out << in.rdbuf();
  }
  ~TestHyphenationPatterns() {
    if (made)
      nftw("sdmc:", Remove, 8, FTW_DEPTH | FTW_PHYS); // with the caches in it
  }
  static int Remove(const char *path, const struct stat *, int, struct FTW *) {
    return remove(path);
  }
  bool made;
};

void TestDocxAlignment() {
  const struct { const char *tag, *book, *left, *justify; } cases[] = {
      {"Q01", "left", "left", "justify"},
      {"Q02", "left", "left", "justify"},
      {"Q03", "center", "center", "center"},
      {"Q04", "right", "right", "right"},
      {"Q05", "right", "right", "right"},
      {"Q06", "left", "left", "justify"},
      {"Q07", "justify", "left", "justify"},
      {"Q08", "justify", "left", "justify"},
      {"Q09", "right", "right", "right"},
      {"Q10", "left", "left", "justify"},
      {"Q11", "center", "center", "center"},
      {"Q12", "center", "center", "center"},
      {"Q13", "right", "right", "right"}};
  for (int mode = 0; mode < 3; ++mode) {
    LayoutRun run(mode, false, 0);
    test::ExpectEq("jc DOCX opens",
                   run.d.Run("TEST_DOCX_READING_DIR", "jc.docx"), 0);
    for (const auto &c : cases) {
      const std::string label =
          "mode " + std::to_string(mode) + " " + c.tag + " alignment";
      test::ExpectStrEq(label.c_str(), run.Alignment(c.tag).c_str(),
                        mode == 0 ? c.book : mode == 1 ? c.left : c.justify);
    }
    test::ExpectEq("jc nothing past the edge", run.d.past_right_edge, 0);
  }
  // What follows a centred or right-aligned heading is aligned as usual,
  // whether the heading holds words or only a picture.
  {
    LayoutRun run(0, false, 0);
    test::ExpectEq("picture heading DOCX opens",
                   run.d.Run("TEST_DOCX_READING_DIR", "headpicture.docx"), 0);
    const char *after[] = {"Q01", "Q02", "Q03", "Q04"};
    const char *label[] = {"centred picture", "centred words and picture",
                           "right picture", "right words and picture"};
    for (int i = 0; i < 4; ++i)
      test::ExpectStrEq((std::string("after a ") + label[i] + " heading").c_str(),
                        run.Alignment(after[i]).c_str(), "left");
  }
  const struct { const char *doc, *tag, *expected; } defaults[] = {
      {"jcdefaults.docx", "Q01", "justify"},
      {"jcdefaults.docx", "Q02", "left"},
      {"jcdefaults.docx", "Q03", "left"},
      {"jcdefaults.docx", "Q04", "center"},
      {"jcnormal.docx", "Q01", "right"},
      {"jcnormal.docx", "Q02", "left"}};
  for (const auto &c : defaults) {
    LayoutRun run(0, false, 0);
    test::ExpectEq("default jc DOCX opens",
                   run.d.Run("TEST_DOCX_READING_DIR", c.doc), 0);
    test::ExpectStrEq((std::string(c.doc) + " " + c.tag).c_str(),
                      run.Alignment(c.tag).c_str(), c.expected);
  }
  // A new page keeps the alignment in effect.
  for (int mode : {0, 2}) {
    LayoutRun run(mode, false, 0);
    test::ExpectEq("centred DOCX opens",
                   run.d.Run("TEST_DOCX_READING_DIR", "long-center.docx"), 0);
    test::ExpectGt("centred DOCX has pages", run.d.book->GetPageCount(), 1);
    test::ExpectStrEq("centred over pages", run.Alignment("Q01").c_str(),
                      "center");
    const std::vector<DrawnDoc::Line> title = run.Paragraph("Q00");
    test::ExpectTrue("centred heading",
                     !title.empty() && title[0].left - title[0].margin > 20);
  }
}

void TestDocxHyphenation() {
  TestHyphenationPatterns patterns;
  for (const char *doc : {"langdefaults.docx", "langnormal.docx"}) {
    LayoutRun on(0, true, 0), off(0, false, 0);
    test::ExpectEq("language DOCX opens",
                   on.d.Run("TEST_DOCX_READING_DIR", doc), 0);
    off.d.Run("TEST_DOCX_READING_DIR", doc);
    test::ExpectStrEq("language from the styles",
                      on.d.book->GetLanguage().c_str(), "es-ES");
    test::ExpectGt("justified text hyphenates", on.Hyphens("Q01"), 0);
    // As for EPUB, the dictionary only splits words of justified text.
    test::ExpectEq("left text is not hyphenated", on.Hyphens("Q02"), 0);
    LayoutRun forced(2, true, 0);
    forced.d.Run("TEST_DOCX_READING_DIR", doc);
    test::ExpectGt("forced justify hyphenates", forced.Hyphens("Q02"), 0);
    test::ExpectStrEq("hyphenated justified", on.Alignment("Q01").c_str(),
                      "justify");
    test::ExpectEq("headings are not hyphenated", on.Hyphens("Q03"), 0);
    test::ExpectEq("switched off", off.Hyphens("Q01"), 0);
    test::ExpectEq("hyphens stay on screen", on.d.past_right_edge, 0);
  }
  LayoutRun none(0, true, 0);
  test::ExpectEq("DOCX without language opens",
                 none.d.Run("TEST_DOCX_READING_DIR", "langnone.docx"), 0);
  test::ExpectEq("no language, no hyphens",
                 none.Hyphens("Q01"), 0);
}

void TestDocxAroundJustified() {
  TestHyphenationPatterns patterns;
  for (unsigned char orientation : {0, 1, 2}) {
    LayoutRun run(0, true, 0, orientation);
    test::ExpectEq("mixed DOCX opens",
                   run.d.Run("TEST_DOCX_READING_DIR", "mixed.docx"), 0);
    for (const char *tag : {"Q01", "Q03", "Q06", "Q07"})
      test::ExpectStrEq((std::string("mixed ") + tag).c_str(),
                        run.Alignment(tag).c_str(), "justify");
    const std::vector<DrawnDoc::Line> row = run.Paragraph("Q02");
    test::ExpectTrue("a table row stays left",
                     !row.empty() && row[0].left == row[0].margin &&
                         row[0].text.find("| otra") != std::string::npos);
    const std::vector<DrawnDoc::Line> top = run.Paragraph("Q04"),
                                      nested = run.Paragraph("Q05");
    test::ExpectTrue("list paragraphs drawn", top.size() > 1 && nested.size() > 1);
    if (top.size() > 1 && nested.size() > 1) {
      test::ExpectEq("top level list at the margin", top[0].left, top[0].margin);
      test::ExpectGt("nested list indented", nested[0].left, nested[0].margin);
      test::ExpectEq("its next lines too", nested[1].left, nested[0].left);
    }
    test::ExpectEq("mixed nothing past the edge", run.d.past_right_edge, 0);
    test::ExpectEq("mixed nothing overlaps", run.d.overlaps, 0);
    // The note popup joins hyphenated words again.
    std::vector<uint32_t> label = {'[', '1', ']'}, note;
    for (int pg = 0; pg < run.d.book->GetPageCount(); ++pg) {
      Page *page = run.d.book->GetPage(pg);
      if (footnote_utils::ExtractDocxNote(page->GetBuffer(), page->GetLength(),
                                          NULL, 0, label, &note,
                                          &page->GetSearchEvents()))
        break;
    }
    const std::string text(note.begin(), note.end());
    test::ExpectStrContains("note found", text.c_str(), "Nota la internac");
    test::ExpectTrue("note words are whole",
                     text.find("- ") == std::string::npos);
  }
}

void TestDocxParagraphSpacing() {
  int gap[3] = {0, 0, 0};
  for (int spacing = 0; spacing < 3; ++spacing) {
    LayoutRun run(0, false, (unsigned char)spacing);
    test::ExpectEq("spacing DOCX opens",
                   run.d.Run("TEST_DOCX_READING_DIR", "spacing.docx"), 0);
    const std::vector<DrawnDoc::Line> a = run.Paragraph("Q01"),
                                      b = run.Paragraph("Q02");
    if (a.empty() || b.empty())
      test::Fail("spacing paragraphs missing");
    else
      gap[spacing] = b[0].y - a[0].y;
  }
  // As for EPUB: 0 and 1 leave one blank line, 2 leaves two.
  test::ExpectEq("spacing 1 as 0", gap[1], gap[0]);
  test::ExpectGt("spacing 2 is wider", gap[2], gap[1]);
}

void TestDocxNothingPastTheEdge() {
  for (const char *doc : {"scripts.docx", "longword.docx"}) {
    for (int font_size : {10, 12, 14}) {
      DrawnDoc d(0, font_size);
      test::ExpectEq("edge DOCX opens",
                     d.Run("TEST_DOCX_READING_DIR", doc), 0);
      test::ExpectEq((std::string(doc) + " px" + std::to_string(font_size) +
                      " past the right edge").c_str(),
                     d.past_right_edge, 0);
    }
  }
  LayoutRun run(0, false, 0);
  test::ExpectEq("tabbed heading opens",
                 run.d.Run("TEST_DOCX_READING_DIR", "tabheading.docx"), 0);
  test::ExpectEq("tabbed heading stays on screen", run.d.past_right_edge, 0);
  for (const DrawnDoc::Line &l : run.d.lines)
    test::ExpectTrue("tabbed heading centred",
                     std::abs((l.left - l.margin) - (l.edge - l.right)) <= 20);
}

void TestOdtLayout() {
  TestHyphenationPatterns patterns;
  const struct { const char *tag, *book, *left, *justify; } cases[] = {
      {"Q01", "justify", "left", "justify"}, // automatic over common style
      {"Q02", "left", "left", "justify"},    // its own wins over the parent
      {"Q03", "center", "center", "center"},
      {"Q04", "right", "right", "right"},
      {"Q05", "right", "right", "right"},    // start, right to left
      {"Q06", "left", "left", "justify"},
      {"Q07", "justify", "left", "justify"},
      {"Q09", "justify", "left", "justify"},
      {"Q10", "justify", "left", "justify"},
      {"Q12", "justify", "left", "justify"}};
  for (int mode = 0; mode < 3; ++mode) {
    LayoutRun run(mode, true, 0);
    test::ExpectEq("layout ODT opens",
                   run.d.Run("TEST_ODT_READING_DIR", "layout.odt"), 0);
    test::ExpectStrEq("ODT language", run.d.book->GetLanguage().c_str(),
                      "es-ES");
    for (const auto &c : cases) {
      // Q10 is interrupted by its note.
      if (std::string(c.tag) == "Q10")
        continue;
      const std::string label =
          "ODT mode " + std::to_string(mode) + " " + c.tag;
      test::ExpectStrEq(label.c_str(), run.Alignment(c.tag).c_str(),
                        mode == 0 ? c.book : mode == 1 ? c.left : c.justify);
    }
    test::ExpectEq("ODT nothing past the edge", run.d.past_right_edge, 0);
    test::ExpectEq("ODT nothing overlaps", run.d.overlaps, 0);
    const std::string all = run.d.Joined();
    for (const char *piece : {"Q00 Titulo", "Q08 celda", "nota1",
                              "Q11 cuerpo de la nota", "uno dos", "tres", "cuatro"})
      test::ExpectStrContains("ODT text kept", all.c_str(), piece);
    const std::vector<DrawnDoc::Line> title = run.Paragraph("Q00"),
                                      cell = run.Paragraph("Q08");
    test::ExpectTrue("ODT centred heading",
                     !title.empty() && title[0].left - title[0].margin > 20);
    test::ExpectTrue("ODT table row stays left",
                     !cell.empty() && cell[0].left == cell[0].margin);
    if (mode == 0) {
      test::ExpectGt("ODT justified text hyphenates", run.Hyphens("Q01"), 0);
      test::ExpectEq("ODT left text is not hyphenated", run.Hyphens("Q06"), 0);
    }
  }
  LayoutRun none(0, true, 0);
  test::ExpectEq("ODT without language opens",
                 none.d.Run("TEST_ODT_READING_DIR", "nolanguage.odt"), 0);
  test::ExpectEq("ODT no language, no hyphens", none.Hyphens("Q01"), 0);
}

// Every numbered word of a document reaches a screen, whatever line it falls on.
void TestDocxLosesNoLine() {
  const struct { const char *name; int first, last; } docs[] = {
      {"nbspwrap.docx", 20, 1800}, {"tabpicture.docx", 0, 600}};
  for (const auto &doc : docs) {
    for (unsigned char orientation : {0, 1, 2}) {
      for (int font_size : {10, 12, 14, 16}) {
        DrawnDoc d(orientation, font_size);
        const std::string label = std::string(doc.name) + " o" +
            std::to_string(orientation) + " px" + std::to_string(font_size);
        test::ExpectEq((label + " opens").c_str(),
                       d.Run("TEST_DOCX_READING_DIR", doc.name), 0);
        const std::string drawn = d.Joined();
        int missing = 0;
        for (int i = doc.first; i < doc.last; ++i) {
          char word[8];
          snprintf(word, sizeof(word), "W%04d", i);
          missing += drawn.find(word) == std::string::npos;
        }
        test::ExpectEq((label + " words lost").c_str(), missing, 0);
      }
    }
  }
}

// Every word of the document must reach a screen, whatever opens it.
void TestDocxDrawsEveryWord() {
  const struct { const char *name, *title; int images; } docs[] = {
      {"lost-plain.docx", "Start title", 0},
      {"lost-bold.docx", "Bold title", 0},
      {"lost-italic.docx", "Italic title", 0},
      {"lost-picturestart.docx", "Picture title", 1},
      {"lost-picture.docx", "Start title", 1}};
  for (const auto &doc : docs) {
    std::string expected = doc.title;
    for (int i = 1; i < 500; ++i)
      expected += " w" + std::to_string(i);
    for (unsigned char orientation : {0, 1, 2}) {
      for (int font_size : {10, 12, 14, 18}) {
        DrawnDoc d(orientation, font_size);
        const std::string label = std::string(doc.name) + " o" +
            std::to_string(orientation) + " px" + std::to_string(font_size);
        test::ExpectEq((label + " opens").c_str(),
                       d.Run("TEST_DOCX_READING_DIR", doc.name), 0);
        test::ExpectStrEq((label + " draws every word").c_str(),
                          d.Joined().c_str(), expected.c_str());
        test::ExpectEq((label + " draws its picture").c_str(), d.images, doc.images);
      }
    }
  }
}

// A drawing inside a text box must not end the box, and the box's own
// paragraphs follow the paragraph that holds it.
void TestDocxTextBoxes() {
  for (unsigned char orientation : {0, 2}) {
    DrawnDoc d(orientation, 12);
    test::ExpectEq("text box DOCX opens",
                   d.Run("TEST_DOCX_READING_DIR", "textbox.docx"), 0);
    test::ExpectStrEq("text box words and order", d.Joined().c_str(),
        "Before. THIS SENTENCE MUST BE VISIBLE. Figure one After the choice. "
        "Choice words Old box second line Host goes on. Nested Deeper After.");
    test::ExpectEq("every picture of a box shows", d.images, 2);
  }
}

// The index names what the page shows, and only real headings.
void TestDocxChapterIndex() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectEq("index DOCX opens", OpenDocx(&book, "index.docx"), 0);
  std::string titles;
  for (const ChapterEntry &c : book.GetChapters())
    titles += c.title + "|";
  test::ExpectStrEq("index titles", titles.c_str(),
      "After Break Heading|Two Lines|Tab Heading|Spider-Man|minus -five|"
      "Real Title|Numbered Heading|");
  test::ExpectEq("a heading after its own page break is listed on the new page",
                 book.GetChapters()[0].page,
                 PageContaining(&book, "After Break Heading"));
  const std::string all = BookText(&book);
  test::ExpectStrContains("space before a non-breaking hyphen", all.c_str(), "minus -five");
  test::ExpectTrue("no list marker on a heading",
                   all.find("- Numbered Heading") == std::string::npos);
  test::ExpectStrContains("list items keep their marker", all.c_str(), "- Numbered item");
}

// A paragraph Word marks as right to left is drawn so, whatever it starts with.
void TestDocxStatedDirection() {
  DrawnDoc d(0, 12);
  test::ExpectEq("stated-direction DOCX opens",
                 d.Run("TEST_DOCX_READING_DIR", "rtlstated.docx"), 0);
  test::ExpectEq("one line", (int)d.lines.size(), 1);
  test::ExpectTrue("on the right, Hebrew before the Latin word",
                   d.lines.size() == 1 && d.lines[0].right == d.lines[0].edge &&
                       d.words.size() == 2 && d.words[1] == "LATIN");
}

// Text continued after a style change, in the layout shared with ODT and EPUB
// preformatted text.
void TestSharedWrapping() {
  for (unsigned char orientation : {0, 2}) {
    for (int font_size : {10, 12, 14, 18}) {
      DrawnDoc d(orientation, font_size);
      test::ExpectEq("alternating DOCX opens",
                     d.Run("TEST_DOCX_READING_DIR", "alternating.docx"), 0);
      const std::string label = "o" + std::to_string(orientation) + " px" +
          std::to_string(font_size);
      test::ExpectEq((label + " nothing past the right edge").c_str(),
                     d.past_right_edge, 0);
      DrawnDoc r(orientation, font_size);
      test::ExpectEq("RTL DOCX opens",
                     r.Run("TEST_DOCX_READING_DIR", "rtlbold.docx"), 0);
      test::ExpectEq((label + " RTL bold does not print over text").c_str(),
                     r.overlaps, 0);
      test::ExpectEq((label + " a Latin word in RTL text stays on screen").c_str(),
                     r.past_right_edge, 0);
      test::ExpectStrContains((label + " Latin word drawn").c_str(),
                              r.Joined().c_str(), "LATIN");
    }
    DrawnDoc d(orientation, 12);
    test::ExpectEq("spans ODT opens",
                   d.Run("TEST_ODT_READING_DIR", "spans.odt"), 0);
    int whole = 0;
    for (const std::string &w : d.words)
      whole += w == "quartz";
    test::ExpectEq("an ODT span never splits a word", whole, 60);
  }
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(getenv("TEST_ODT_READING_DIR"));
  book.SetFileName("headings.odt");
  test::ExpectEq("headings ODT opens", book_parser::Open(&book), 0);
  test::ExpectEq("ODT headings listed", (int)book.GetChapters().size(), 20);
  for (const ChapterEntry &c : book.GetChapters())
    test::ExpectEq(("ODT chapter page " + c.title).c_str(), c.page,
                   PageContaining(&book, c.title.c_str()));
}

// An ODT chapter title has spaces only where the heading has them.
void TestOdtChapterTitles() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(getenv("TEST_ODT_READING_DIR"));
  book.SetFileName("titles.odt");
  test::ExpectEq("titles ODT opens", book_parser::Open(&book), 0);
  const char *titles[] = {"R & D",        "Intro",
                          "Two words",    "Tab stop",
                          "Broken title", "Spaced out title",
                          "Note1 body end"};
  test::ExpectEq("titles ODT chapters", (int)book.GetChapters().size(), 7);
  for (size_t i = 0; i < book.GetChapters().size(); ++i)
    test::ExpectStrEq("ODT chapter title", book.GetChapters()[i].title.c_str(),
                      titles[i]);
}

// ODT comments and tracked deletions stay out, without cutting the sentence.
void TestOdtHiddenText() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(getenv("TEST_ODT_READING_DIR"));
  book.SetFileName("hidden.odt");
  test::ExpectEq("hidden ODT opens", book_parser::Open(&book), 0);
  std::string all;
  for (int p = 0; p < book.GetPageCount(); ++p)
    for (const std::string &line :
         page_text_extract_utils::ExtractTextLinesFromPage(book.GetPage(p)))
      all += line + '\n';
  test::ExpectTrue("no comment or deleted text",
                   all.find("HIDDEN") == std::string::npos);
  test::ExpectStrContains("commented sentence in one piece", all.c_str(),
                          "Uno dos tres fin.\n");
  test::ExpectStrContains("text after a leading comment", all.c_str(), "Otro.");
  test::ExpectEq("only the real heading is listed",
                 (int)book.GetChapters().size(), 1);
  test::ExpectStrEq("heading title", book.GetChapters()[0].title.c_str(),
                    "Title");
}

// A damaged ODT reports what a damaged DOCX does.
void TestDamagedOdtError() {
  const std::string root = getenv("TEST_ODT_READING_DIR");
  const auto open = [&root](const char *name) {
    Text text;
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    book.SetFolderName(root.c_str());
    book.SetFileName(name);
    return (int)book_parser::Open(&book);
  };
  std::ofstream((root + "/nozip.odt").c_str(), std::ios::binary) << "not a zip";
  test::ExpectEq("an ODT that is not a ZIP", open("nozip.odt"),
                 (int)BOOK_ERR_CORRUPT);
  test::ExpectEq("an ODT without content.xml", open("nocontent.odt"),
                 (int)BOOK_ERR_CORRUPT);
  test::ExpectEq("an ODT with broken XML", open("badxml.odt"),
                 (int)BOOK_ERR_CORRUPT);
}

// Markdown headings are its index, on the page where each is finally drawn.
void TestMarkdownChapters() {
  const std::string root = getenv("TEST_CBZ_READING_DIR");
  std::string source;
  for (int i = 0; i < 60; ++i) {
    char head[32];
    snprintf(head, sizeof(head), "Head%02d", i);
    if (i % 4 == 3)
      source += std::string(head) + "\n---\n\n";
    else
      source += std::string(1 + i % 4, '#') + " " + head + "\n\n";
    for (int w = 0; w < 7 + i; ++w)
      source += "filler ";
    source += "\n\n";
  }
  source += "Setext **top** `one`\n===\n\nend\n";
  std::ofstream((root + "/chapters.md").c_str(), std::ios::binary) << source;
  for (unsigned char orientation : {0, 1, 2}) {
    DrawnDoc d(orientation, 12);
    test::ExpectEq("Markdown opens",
                   d.Run("TEST_CBZ_READING_DIR", "chapters.md"), 0);
    const std::vector<ChapterEntry> &chapters = d.book->GetChapters();
    test::ExpectEq("Markdown headings listed", (int)chapters.size(), 61);
    for (int i = 0; i < 60; ++i) {
      const ChapterEntry &c = chapters[i];
      char head[32];
      snprintf(head, sizeof(head), "Head%02d", i);
      test::ExpectStrEq("Markdown chapter title", c.title.c_str(), head);
      // #, ##, ### and a --- underline.
      test::ExpectEq("Markdown chapter level", (int)c.level,
                     i % 4 == 3 ? 1 : i % 4);
      test::ExpectEq((std::string("Markdown chapter page ") + head).c_str(),
                     c.page, PageContaining(d.book.get(), head));
    }
    test::ExpectStrEq("inline marks are not part of the title",
                      chapters[60].title.c_str(), "Setext top one");
    test::ExpectEq("= underline is a top heading", (int)chapters[60].level, 0);
  }
}

// The blank line Markdown leaves under a heading counts: the heading and its
// first line of text share a screen.
void TestMarkdownKeepWithNext() {
  const std::string root = getenv("TEST_CBZ_READING_DIR");
  std::string source;
  for (int i = 0; i < 80; ++i) {
    char head[32];
    snprintf(head, sizeof(head), "Head%02d", i);
    if (i % 3 == 2)
      source += std::string(head) + "\n---\n\n";
    else
      source += std::string(1 + i % 3, '#') + " " + head + "\n\n";
    for (int w = 0; w < 5 + i % 17 * 3; ++w)
      source += "filler ";
    source += "\n\n";
  }
  std::ofstream((root + "/keep.md").c_str(), std::ios::binary) << source;
  for (unsigned char orientation : {0, 1, 2}) {
    for (int font_size : {10, 12, 14}) {
      DrawnDoc d(orientation, font_size);
      test::ExpectEq("keep-with-next Markdown opens",
                     d.Run("TEST_CBZ_READING_DIR", "keep.md"), 0);
      int stranded = 0, headings = 0;
      for (size_t i = 0; i + 1 < d.words.size(); ++i) {
        if (d.words[i].compare(0, 4, "Head") != 0)
          continue;
        headings++;
        stranded += d.word_screen[i] != d.word_screen[i + 1];
      }
      test::ExpectEq("all Markdown headings drawn", headings, 80);
      test::ExpectEq("no Markdown heading alone at the foot of a screen",
                     stranded, 0);
      for (const ChapterEntry &c : d.book->GetChapters())
        test::ExpectEq(("Markdown heading page " + c.title).c_str(), c.page,
                       PageContaining(d.book.get(), c.title.c_str()));
    }
  }
}

// A small picture alone keeps its own line, and a heading is never left alone
// at the foot of a screen.
void TestDocxBlocks() {
  for (unsigned char orientation : {0, 1, 2}) {
    DrawnDoc d(orientation, 12);
    test::ExpectEq("small picture DOCX opens",
                   d.Run("TEST_DOCX_READING_DIR", "smallpicture.docx"), 0);
    test::ExpectEq("small pictures drawn", d.images, 12);
    int indented = 0;
    for (size_t i = 0; i < d.words.size(); ++i)
      indented += d.word_x[i] != d.text.margin.left;
    test::ExpectEq("text after a small picture starts its own line", indented, 0);
    for (int font_size : {10, 12, 14}) {
      DrawnDoc k(orientation, font_size);
      test::ExpectEq("keep-with-next DOCX opens",
                     k.Run("TEST_DOCX_READING_DIR", "keep.docx"), 0);
      int stranded = 0, headings = 0;
      for (size_t i = 0; i + 1 < k.words.size(); ++i) {
        if (k.words[i].compare(0, 4, "Head") != 0)
          continue;
        headings++;
        stranded += k.word_screen[i] != k.word_screen[i + 1];
      }
      test::ExpectEq("all headings drawn", headings, 80);
      test::ExpectEq("no heading alone at the foot of a screen", stranded, 0);
      for (const ChapterEntry &c : k.book->GetChapters())
        test::ExpectEq(("heading page " + c.title).c_str(), c.page,
                       PageContaining(k.book.get(), c.title.c_str()));
    }
  }
}

// Parts are found through the package relationships, not by their usual names.
// The spaces around a picture stay on their own side of it, and a line under a
// block picture does not start with one.
void TestDocxPictureInSentence() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectEq("sentence picture DOCX opens", OpenDocx(&book, "sentencepicture.docx"), 0);
  std::string flat;
  for (int pg = 0; pg < book.GetPageCount(); ++pg) {
    Page *page = book.GetPage(pg);
    for (int i = 0; i < page->GetLength(); ++i) {
      const u32 c = page->GetBuffer()[i];
      if (c == TEXT_IMAGE) {
        flat += '@';
        ++i;
      } else if (c == TEXT_IMAGE_PLAN) {
        i += 3;
      } else if (c == '\n' || (c >= 32 && c < 128)) {
        flat += (char)c;
      }
    }
  }
  test::ExpectStrContains("spaces around an inline picture", flat.c_str(),
                          "Press the @ button.");
  test::ExpectTrue("text under a block picture is not indented",
                   flat.find("@this.") != std::string::npos ||
                       flat.find("\nthis.") != std::string::npos);
}

void TestDocxPackageParts() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectEq("moved parts open", OpenDocx(&book, "moved.docx"), 0);
  const std::string all = BookText(&book);
  test::ExpectStrContains("moved body", all.c_str(), "Body cites");
  test::ExpectStrContains("moved footnote", all.c_str(), "MOVED FOOTNOTE");
  test::ExpectStrContains("moved endnote", all.c_str(), "MOVED ENDNOTE");
  test::ExpectEq("moved styles give the chapter and Notes",
                 (int)book.GetChapters().size(), 2);
  test::ExpectEq("pictures of body and notes", book.GetInlineImageCount(), 3);
  for (u16 id = 0; id < book.GetInlineImageCount(); ++id) {
    image_memory::Bytes bytes;
    test::ExpectTrue("moved picture loads",
                     book.ReadInlineImageSource(id, &bytes) && bytes.size() > 8);
  }
  const struct { const char *name, *words; } others[] = {
      {"document2.docx", "Second name."}, {"norels.docx", "Default place."},
      {"badrels.docx", "Default place."}};
  for (const auto &o : others) {
    test::ExpectEq(o.name, OpenDocx(&book, o.name), 0);
    test::ExpectStrContains(o.name, BookText(&book).c_str(), o.words);
  }
}

// A picture is drawn at the size the document gives it, never wider than the
// screen; without a size, as before.
void TestDocxPictureSizes() {
  for (unsigned char orientation : {0, 2}) {
    DrawnDoc d(orientation, 12);
    test::ExpectEq("sizes DOCX opens", d.Run("TEST_DOCX_READING_DIR", "sizes.docx"), 0);
    std::string widths;
    for (int page = 0; page < d.book->GetPageCount(); ++page) {
      Page *current = d.book->GetPage(page);
      current->Draw(&d.text);
      for (const auto &entry : current->GetRenderedSelectables())
        if (entry.kind == Page::IMAGE)
          widths += std::to_string(entry.bounds.x1 - entry.bounds.x0) + " ";
    }
    test::ExpectStrEq("picture widths", widths.c_str(), "100 80 200 200 200 ");
  }
}

// A table row is one line with its cells apart; no cell or picture is lost.
// The visible lines of a book, each ended by '/'.
std::string DocxLines(Book *book) {
  std::string lines, line;
  for (int pg = 0; pg < book->GetPageCount(); ++pg) {
    Page *page = book->GetPage(pg);
    const u32 *buf = page->GetBuffer();
    for (int i = 0; i <= page->GetLength(); ++i) {
      const u32 c = i < page->GetLength() ? buf[i] : '\n';
      if (c == TEXT_LINK_START) {
        ++i; // its argument is not a character
      } else if (c == TEXT_IMAGE_PLAN) {
        i += 3;
      } else if (c == TEXT_LINE_START_X) {
        // A block margin (nested lists), shown as the spaces it is as wide as.
        line.append((buf[++i] - book->GetText()->margin.left) /
                        book->GetText()->GetAdvance(' '), ' ');
      } else if (c == 0x2022) {
        line += "*";
      } else if (c >= 32 && c < 128) {
        line.push_back((char)c);
      } else if (c == '\n' && !line.empty()) {
        lines += line + "/";
        line.clear();
      }
    }
  }
  return lines;
}

// List paragraphs carry Word's numbers, headings theirs in the index too.
void TestDocxNumbering() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  const char *expected =
      "1. alpha/  1.1. beta/    (i) gamma/  1.2. delta/2. eps/  2.1. zeta/4. eta/"
      "5. theta/6. iota/7. kappa/* lambda/  * mu/Z) nu/AA) xi/Art. 1 omicron/"
      "I. pi/  1.1 rho/01 sigma/  1st tau/02 upsilon/  2nd phi/chi/H: letters/"
      "unknown/removed/* styled/  * substyled/  * direct level/Host/boxed/cites[1]/"
      "9. after/1 Results/1.1 Detail/1.2 Derived/Unnumbered/Bulleted/"
      "Item | * x/* y | z/Notes/[1] Note text./1. noteitem/2. second/";
  for (const char *name : {"numbering.docx", "numbering-usual.docx"}) {
    test::ExpectEq("numbered DOCX opens", OpenDocx(&book, name), 0);
    test::ExpectStrEq(name, DocxLines(&book).c_str(), expected);
    std::string chapters;
    for (const ChapterEntry &c : book.GetChapters())
      chapters += c.title + "/";
    test::ExpectStrEq("numbered chapter titles", chapters.c_str(),
                      "1 Results/1.1 Detail/1.2 Derived/Unnumbered/Bulleted/Notes/");
  }
  // The popup gets the whole note from the pages the loader really makes.
  test::ExpectEq("numbered DOCX reopens", OpenDocx(&book, "numbering.docx"), 0);
  std::vector<uint32_t> note;
  for (int pg = 0; pg < book.GetPageCount() && note.empty(); ++pg) {
    Page *page = book.GetPage(pg);
    footnote_utils::ExtractDocxNote(page->GetBuffer(), page->GetLength(), NULL,
                                    0, {'[', '1', ']'}, &note);
  }
  std::string whole;
  for (uint32_t c : note)
    whole.push_back(c < 128 ? (char)c : '?');
  test::ExpectStrEq("whole DOCX note", whole.c_str(),
                    "[1] Note text. 1. noteitem 2. second");
  test::ExpectEq("broken numbering opens", OpenDocx(&book, "numbering-broken.docx"), 0);
  const std::string plain = DocxLines(&book);
  test::ExpectTrue("broken numbering keeps the plain dash",
                   plain.find("- alpha/- beta/- gamma/") != std::string::npos);
  test::ExpectTrue("broken numbering leaves headings alone",
                   plain.find("/Results/Detail/") != std::string::npos);
  DrawnDoc d(0, 12);
  test::ExpectEq("numbered DOCX draws",
                 d.Run("TEST_DOCX_READING_DIR", "numbering.docx"), 0);
  test::ExpectTrue("markers are drawn",
                   d.Joined().find("1.1. beta") != std::string::npos);
}

void TestDocxTables() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectEq("table DOCX opens", OpenDocx(&book, "table.docx"), 0);
  std::string lines, line;
  for (int pg = 0; pg < book.GetPageCount(); ++pg) {
    Page *page = book.GetPage(pg);
    const u32 *buf = page->GetBuffer();
    for (int i = 0; i <= page->GetLength(); ++i) {
      const u32 c = i < page->GetLength() ? buf[i] : '\n';
      if (c == TEXT_IMAGE_PLAN) {
        i += 3; // its arguments are not characters
      } else if (c >= 32 && c < 128) {
        line.push_back((char)c);
      } else if (c == '\n' && !line.empty()) {
        lines += line + "/";
        line.clear();
      }
    }
  }
  test::ExpectStrEq("table rows", lines.c_str(),
      "Start./A1 | B1 | C1/A2 | - | C2/- | B4 | -/Solo one/Solo two/One/Two | Three/"
      "Outer | n1 | n2/n3 | n4/tail/Beside/ | Icon/End./");
  DrawnDoc d(0, 12);
  test::ExpectEq("table DOCX draws", d.Run("TEST_DOCX_READING_DIR", "table.docx"), 0);
  test::ExpectEq("pictures in cells are drawn", d.images, 2);
}

// Pages start where Word starts them, and no blank page is added.
void TestDocxPageBreaks() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectEq("breaks DOCX opens", OpenDocx(&book, "breaks.docx"), 0);
  std::string pages;
  for (int i = 0; i < 10; ++i)
    pages += std::to_string(PageContaining(&book, ("mark" + std::to_string(i)).c_str())) + " ";
  // 1: direct; 2: by base style; 3: turned off; 4: one break, not two;
  // 6: a section without a heading; 7 and 8: a heading opening a section.
  test::ExpectStrEq("page of each paragraph", pages.c_str(), "0 1 2 2 3 3 3 4 5 5 ");
  test::ExpectEq("no blank pages", book.GetPageCount(), 6);
  test::ExpectEq("break headings listed", (int)book.GetChapters().size(), 3);
  for (const ChapterEntry &c : book.GetChapters())
    test::ExpectEq(("break chapter page " + c.title).c_str(), c.page,
                   PageContaining(&book, c.title.c_str()));
}

void TestDocxRich() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  test::ExpectEq("rich DOCX opens", OpenDocx(&book, "rich.docx"), 0);
  const FlatBook flat = FlattenBook(&book);

  // Step 1: run formatting.
  test::ExpectEq("w:b is bold", StyleOf(flat, "BOLDWORD"), 1);
  test::ExpectEq("w:i is italic", StyleOf(flat, "ITALWORD"), 2);
  test::ExpectEq("character style bold", StyleOf(flat, "STRONGSTYLE"), 1);
  test::ExpectEq("w:b val=0 is plain", StyleOf(flat, "NOTBOLD"), 0);
  test::ExpectEq("w:u single underlines", StyleOf(flat, "UNDERWORD"), 4);
  test::ExpectEq("w:u none is plain", StyleOf(flat, "NOUNDER"), 0);
  test::ExpectEq("w:strike strikes through", StyleOf(flat, "STRIKEWORD"), 8);
  test::ExpectEq("bold and italic combine", StyleOf(flat, "BOTHWORD"), 3);
  test::ExpectEq("character style basedOn chain", StyleOf(flat, "DERIVEDSTYLE"), 3);
  test::ExpectEq("direct run property overrides the character style", StyleOf(flat, "OVERRIDDEN"), 0);
  test::ExpectEq("vertAlign superscript", StyleOf(flat, "SUPERWORD"), 16);
  test::ExpectEq("paragraph style run properties", StyleOf(flat, "QUOTEPARA"), 2);
  test::ExpectEq("heading style run properties", StyleOf(flat, "Rich Title"), 1);
  test::ExpectTrue("w:vanish text is hidden", flat.text.find("HIDDENWORD") == std::string::npos);
  test::ExpectTrue("text after a hidden run stays", flat.text.find("AFTERHIDDEN") != std::string::npos);
  test::ExpectEq("plain text after formatting is plain", StyleOf(flat, "Intro paragraph."), 0);
  test::ExpectEq("plain text after the last run", StyleOf(flat, "Tail paragraph."), 0);
  test::ExpectEq("paragraph-mark rPr does not format the text", StyleOf(flat, "Fact one"), 0);
  const std::string plain = BookText(&book);
  test::ExpectStrContains("styled words stay searchable", plain.c_str(), "BOLDWORD ITALWORD");
  ExpectSearch(&book, "BOLDWORD");

  // Step 2: footnotes and endnotes.
  test::ExpectTrue("footnote text is appended", flat.text.find("FOOTNOTE ONE text") != std::string::npos);
  test::ExpectTrue("second footnote keeps its own run", flat.text.find("FOOTNOTE TWO NOTEBOLD") != std::string::npos);
  test::ExpectEq("bold inside a note", StyleOf(flat, "NOTEBOLD"), 1);
  test::ExpectTrue("endnote text is appended", flat.text.find("ENDNOTE TEXT") != std::string::npos);
  test::ExpectTrue("unreferenced note is dropped", flat.text.find("UNREFERENCED") == std::string::npos);
  test::ExpectTrue("separator notes are dropped", flat.text.find("separator") == std::string::npos);
  test::ExpectTrue("reference marks are numbered by citation order",
                   flat.text.find("Fact one[1] and fact two[2] end.") != std::string::npos);
  test::ExpectTrue("endnote reference mark", flat.text.find("Endnote here[e1].") != std::string::npos);
  const int note_page = PageOfText(flat, "FOOTNOTE ONE text");
  const int tail_page = PageOfText(flat, "Tail paragraph.");
  test::ExpectTrue("Notes section follows the body", note_page > tail_page && tail_page >= 0);
  bool notes_chapter = false;
  for (size_t i = 0; i < book.GetChapters().size(); ++i)
    notes_chapter = notes_chapter || (book.GetChapters()[i].title == "Notes");
  test::ExpectTrue("Notes section is a chapter", notes_chapter);
  const int ref1 = LinkOf(flat, "[1] and fact two");
  const int ref2 = LinkOf(flat, "[2] end.");
  test::ExpectTrue("body reference is an inline link", ref1 > 0 && ref2 > 0 && ref1 != ref2);
  const std::string *href1 = ref1 > 0 ? book.GetInlineLinkHref((u16)ref1) : NULL;
  test::ExpectTrue("reference link target", href1 &&
                   footnote_utils::StripNoteMarker(*href1) == "word/document.xml#fn2");
  test::ExpectTrue("note reference is marked for the popup",
                   href1 && footnote_utils::IsMarkedNoteHref(*href1));
  u16 target = 0xFFFF;
  test::ExpectTrue("reference resolves to the note page",
                   href1 && book.FindChapterAnchorPage(*href1, &target) && (int)target == note_page);
  const size_t label = flat.text.find("[1] FOOTNOTE ONE");
  test::ExpectTrue("note starts with its label", label != std::string::npos);
  const int back = label == std::string::npos ? 0 : flat.link[label];
  const std::string *back_href = back > 0 ? book.GetInlineLinkHref((u16)back) : NULL;
  test::ExpectTrue("note label links back", back_href && *back_href == "word/document.xml#fnref2");
  u16 back_page = 0xFFFF;
  test::ExpectTrue("back link resolves to the citing page",
                   back_href && book.FindChapterAnchorPage(*back_href, &back_page) &&
                       (int)back_page == PageOfText(flat, "Fact one"));
  test::ExpectTrue("endnote label links back", LinkOf(flat, "[e1] ENDNOTE") > 0);

  // Step 3: pictures.
  test::ExpectEq("PNG and JPEG are registered, EMF/external/dangling are not",
                 (int)book.GetInlineImageCount(), 2);
  test::ExpectEq("two image tokens in the pages", (int)flat.images.size(), 2);
  const std::string *img0 = book.GetInlineImagePath(0);
  const std::string *img1 = book.GetInlineImagePath(1);
  test::ExpectTrue("PNG path resolves inside the package", img0 && *img0 == "word/media/image1.png");
  test::ExpectTrue("JPEG path resolves inside the package", img1 && *img1 == "word/media/image2.jpeg");
  image_memory::Bytes bytes;
  test::ExpectTrue("PNG bytes load from the DOCX", book.ReadInlineImageSource(0, &bytes) && bytes.size() > 8);
  InlineImageMetadata meta;
  test::ExpectTrue("PNG decodes with its size", book.GetInlineImageMetadata(0, &meta) &&
                   meta.ok && meta.width == 64 && meta.height == 48);
  test::ExpectTrue("no placeholder for skipped pictures", flat.text.find("illustration") == std::string::npos);
  test::ExpectTrue("text around pictures stays",
                   flat.text.find("Between pictures.") != std::string::npos &&
                   flat.text.find("No placeholder.") != std::string::npos);

  // A styled run that crosses pages keeps its style on every page.
  test::ExpectEq("long styled DOCX opens", OpenDocx(&book, "longstyle.docx"), 0);
  const FlatBook longstyle = FlattenBook(&book);
  const size_t span_begin = longstyle.text.find("LONGBOLD");
  const size_t span_end = longstyle.text.find("tailplain");
  test::ExpectTrue("long styled run is present", span_begin != std::string::npos && span_end != std::string::npos);
  bool all_styled = span_begin != std::string::npos && span_end != std::string::npos;
  for (size_t i = span_begin; all_styled && i + 1 < span_end; ++i)
    all_styled = longstyle.text[i] == ' ' || longstyle.flags[i] == 3;
  test::ExpectTrue("bold italic survives every page break", all_styled);
  test::ExpectGt("styled run spans pages", longstyle.page_of_char[span_end] - longstyle.page_of_char[span_begin], 1);
  test::ExpectEq("plain run after the styled one", span_end == std::string::npos ? -1 : (int)longstyle.flags[span_end], 0);

  // Reopening is deterministic: same pages, links and images.
  test::ExpectEq("rich DOCX reopens for the determinism check", OpenDocx(&book, "rich.docx"), 0);
  const int pages = book.GetPageCount();
  const u32 links = book.GetInlineLinkHrefCount();
  test::ExpectEq("rich DOCX reopens", OpenDocx(&book, "rich.docx"), 0);
  test::ExpectEq("reopen keeps the page count", book.GetPageCount(), pages);
  test::ExpectEq("reopen keeps the link count", (int)book.GetInlineLinkHrefCount(), (int)links);
  test::ExpectEq("reopen keeps the image count", (int)book.GetInlineImageCount(), 2);
  book.Close();

  // A notes part that is not well-formed costs the notes, not the book.
  test::ExpectEq("broken notes part still opens", OpenDocx(&book, "rich-brokennotes.docx"), 0);
  const FlatBook broken = FlattenBook(&book);
  test::ExpectTrue("body survives a broken notes part", broken.text.find("Tail paragraph.") != std::string::npos);
  book.Close();

  // Pictures follow the ebook-images preference.
  bool images_off = true;
  BookContext off_ctx;
  off_ctx.text = &text;
  off_ctx.disable_ebook_images = &images_off;
  Book plain_book(off_ctx);
  test::ExpectEq("rich DOCX opens with images off", OpenDocx(&plain_book, "rich.docx"), 0);
  test::ExpectEq("images off registers no images", (int)plain_book.GetInlineImageCount(), 0);
  test::ExpectTrue("images off keeps the text", BookText(&plain_book).find("Tail paragraph.") != std::string::npos);
  plain_book.Close();
}


// Optional: open every .docx of a private directory (never committed) and
// report what the reader makes of it. Skipped when the variable is unset.
void TestDocxRealDocuments() {
  const char *dir = getenv("TEST_DOCX_REAL_DIR");
  if (!dir || !*dir)
    return;
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  DIR *d = opendir(dir);
  if (!d)
    return;
  std::vector<std::string> names;
  while (struct dirent *e = readdir(d)) {
    const std::string n = e->d_name;
    if (n.size() > 5 && n.compare(n.size() - 5, 5, ".docx") == 0)
      names.push_back(n);
  }
  closedir(d);
  std::sort(names.begin(), names.end());
  for (size_t i = 0; i < names.size(); ++i) {
    book.Close();
    book.SetFolderName(dir);
    book.SetFileName(names[i].c_str());
    book.format = FORMAT_UNDEF;
    const int rc = book_parser::Open(&book);
    test::ExpectEq(("real DOCX opens: " + names[i]).c_str(), rc, 0);
    const FlatBook flat = FlattenBook(&book);
    size_t bold = 0, italic = 0, underline = 0, linked = 0;
    for (size_t k = 0; k < flat.flags.size(); ++k) {
      bold += (flat.flags[k] & 1) ? 1 : 0;
      italic += (flat.flags[k] & 2) ? 1 : 0;
      underline += (flat.flags[k] & 4) ? 1 : 0;
      linked += flat.link[k] ? 1 : 0;
    }
    printf("REAL DOCX %s: pages=%d chapters=%d chars=%zu bold=%zu italic=%zu underline=%zu linked=%zu "
           "links=%u images=%u\n", names[i].c_str(), book.GetPageCount(), (int)book.GetChapters().size(),
           flat.text.size(), bold, italic, underline, linked, (unsigned)book.GetInlineLinkHrefCount(),
           (unsigned)book.GetInlineImageCount());
    test::ExpectGt(("real DOCX paginates: " + names[i]).c_str(), book.GetPageCount(), 0);
    test::ExpectGt(("real DOCX has text: " + names[i]).c_str(), (int)flat.text.size(), 100);
    book.Close();
  }
}

void TestDispatchContentAndCloseBetweenFormats() {
  struct Case {
    const char *name;
    const char *content;
    const char *excluded_markup;
  };
  const Case cases[] = {
      {"basic.txt", "tiny TXT fixture", "tiny FB2 fixture"},
      {"basic.fb2", "tiny FB2 fixture", "<FictionBook"},
      {"basic.rtf", "tiny RTF fixture", "\\rtf1"},
      // The portrait column holds 27 glyphs of 8 px: "fixture" wraps, and
      // BookText adds a space at the line end. Same for "link text" below.
      {"basic.md", "small Markdown  fixture", "**small**"},
  };
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(TEST_FIXTURES_DIR "/books");
  std::string previous_text;
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    book.SetFileName(cases[i].name);
    book.format = FORMAT_UNDEF; // Dispatch must recognize the file extension.
    test::ExpectEq("format dispatch opens actual fixture", book_parser::Open(&book), 0);
    test::ExpectGt("format dispatch creates pages", book.GetPageCount(), 0);
    ExpectSearch(&book, cases[i].content);
    const std::string rendered = BookText(&book);
    test::ExpectStrContains(cases[i].name, rendered.c_str(), cases[i].content);
    test::ExpectTrue("format markup is consumed", rendered.find(cases[i].excluded_markup) == std::string::npos);
    if (i > 0)
      test::ExpectTrue("previous format content is gone", rendered.find(cases[i-1].content) == std::string::npos);
    if (i == 1) {
      const std::vector<ChapterEntry> &chapters = book.GetChapters();
      test::ExpectTrue("FB2 section creates navigation", !chapters.empty());
      test::ExpectStrEq("FB2 section title", chapters[0].title.c_str(), "Chapter 1");
      test::ExpectEq("FB2 basic section is top level", (int)chapters[0].level, 0);
    }
    if (i == 3) {
      test::ExpectStrContains("Markdown link label survives", rendered.c_str(), "link  text");
      test::ExpectTrue("Markdown URL is not visible prose", rendered.find("https://example.com") == std::string::npos);
      test::ExpectStrContains("Markdown first heading survives", rendered.c_str(), "Markdown Chapter");
      test::ExpectStrContains("Markdown second heading survives", rendered.c_str(), "Second Section");
      test::ExpectTrue("Markdown heading markers consumed", rendered.find("# Markdown") == std::string::npos);
    }
    previous_text = rendered;
    book.Close();
    test::ExpectEq("close releases pages", book.GetPageCount(), 0);
    test::ExpectTrue("close releases chapters", book.GetChapters().empty());
    test::ExpectEqU("close releases inline links", book.GetInlineLinkHrefCount(), 0);
  }
  book.SetFileName("basic.md");
  test::ExpectEq("reopen final format", book_parser::Open(&book), 0);
  test::ExpectStrEq("reopen retains exactly the same content", BookText(&book).c_str(), previous_text.c_str());
  book.Close();

  book.SetFileName("missing-audit-fixture.txt");
  test::ExpectTrue("missing TXT returns error", book_parser::Open(&book) != 0);
  test::ExpectEq("failed open exposes no old pages", book.GetPageCount(), 0);
  book.Close();
  book.SetFileName("basic.txt");
  test::ExpectEq("open recovers after missing file", book_parser::Open(&book), 0);
  test::ExpectStrContains("recovery uses requested TXT", BookText(&book).c_str(), "tiny TXT fixture");
  book.Close();
}

void TestZippedFb2MatchesPlain() {
  const char *folder = getenv("TEST_FB2_ZIP_DIR");
  test::ExpectTrue("FB2 zip fixture directory exists", folder != nullptr);
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(folder);
  book.SetFileName("basic.fb2");
  test::ExpectEq("plain FB2 opens", book_parser::Open(&book), 0);
  const std::string plain = BookText(&book);
  const u16 plain_pages = book.GetPageCount();
  test::ExpectStrContains("plain FB2 text", plain.c_str(), "tiny FB2 fixture");
  book.Close();

  for (const char *name : {"basic.fbz", "stored.fb2.zip"}) {
    book.SetFileName(name);
    book.format = FORMAT_UNDEF;
    test::ExpectEq(name, book_parser::Open(&book), 0);
    test::ExpectEq("zipped FB2 page count", book.GetPageCount(), plain_pages);
    test::ExpectTrue("zipped FB2 text equals plain FB2", BookText(&book) == plain);
    test::ExpectTrue("zipped FB2 keeps navigation", !book.GetChapters().empty());
    test::ExpectStrEq("zipped FB2 chapter", book.GetChapters()[0].title.c_str(),
                      "Chapter 1");
    book.Close();
  }

  // Inline images and the cover come from the zipped document too.
  unsigned image_counts[2] = {0, 0};
  const char *image_books[2] = {"images.fb2", "images.fbz"};
  for (int i = 0; i < 2; ++i) {
    book.SetFileName(image_books[i]);
    test::ExpectEq(image_books[i], book_parser::Open(&book), 0);
    image_counts[i] = book.GetInlineImageCount();
    book.Close();
    cover_decode_calls = 0;
    test::ExpectEq("zipped FB2 cover extracts",
                   fb2_parser::ExtractCover(
                       &book, std::string(folder) + "/" + image_books[i]),
                   0);
    test::ExpectEqU("zipped FB2 cover decodes once", cover_decode_calls, 1);
    book.Close();
  }
  test::ExpectTrue("FB2 image fixture has images", image_counts[0] >= 3);
  test::ExpectEqU("zipped FB2 inline images", image_counts[1], image_counts[0]);

  for (const char *name : {"nofb2.fbz", "corrupt.fbz"}) {
    book.SetFileName(name);
    test::ExpectTrue(name, book_parser::Open(&book) != 0);
    book.Close();
  }
}

void TestXmlAllocationFailureAndRecovery() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(TEST_FIXTURES_DIR "/books");
  book.SetFileName("basic.fb2");
  const bool modes[] = {false, true};
  for (bool fulltext : modes) {
    rejected_nothrow_allocations = 0;
    reject_nothrow_allocations = true;
    const int rc = book_parser::Parse(&book, fulltext);
    reject_nothrow_allocations = false;
    test::ExpectEq("XML state allocation failure propagates", rc,
                   XML_ERROR_NO_MEMORY);
    test::ExpectEqU("XML handles the failed allocation once",
                    rejected_nothrow_allocations, 1);
    test::ExpectEq("XML failure creates no pages", book.GetPageCount(), 0);
    test::ExpectTrue("XML failure creates no chapters", book.GetChapters().empty());
    book.Close();
  }
  test::ExpectEq("XML retry succeeds", book_parser::Open(&book), 0);
  test::ExpectStrContains("FB2 recovery preserves text", BookText(&book).c_str(),
                         "tiny FB2 fixture");
  test::ExpectEq("FB2 recovery retains its chapter", (int)book.GetChapters().size(), 1);
  test::ExpectStrEq("FB2 recovery retains chapter label",
                   book.GetChapters()[0].title.c_str(), "Chapter 1");
  book.Close();
}

void TestOdtAndPlainAllocationRecovery() {
  const char *folder = getenv("TEST_ODT_READING_DIR");
  test::ExpectTrue("ODT fixture directory exists", folder != nullptr);
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(folder);
  book.SetFileName("basic.odt");
  test::ExpectEq("real ODT opens", book_parser::Open(&book), 0);
  test::ExpectEq("short ODT occupies one page", book.GetPageCount(), 1);
  // The 216 px column holds 27 glyphs of 8 px, so the line wraps after "& " and
  // BookText adds its own space there.
  test::ExpectStrContains("ODT decodes entities", BookText(&book).c_str(),
                         "ODT first paragraph &  decoded entity.");
  test::ExpectStrContains("ODT keeps final paragraph", BookText(&book).c_str(),
                         "ODT final paragraph.");
  test::ExpectEq("ODT retains both heading targets", (int)book.GetChapters().size(), 2);
  test::ExpectStrEq("ODT first heading", book.GetChapters()[0].title.c_str(), "Chapter One");
  test::ExpectStrEq("ODT nested heading", book.GetChapters()[1].title.c_str(), "Section Two");
  test::ExpectEq("ODT first level", book.GetChapters()[0].level, 0);
  test::ExpectEq("ODT nested level", book.GetChapters()[1].level, 1);
  book.Close();

  rejected_nothrow_allocations = 0;
  reject_nothrow_allocations = true;
  const int odt_rc = book_parser::Open(&book);
  reject_nothrow_allocations = false;
  test::ExpectEq("ODT state allocation failure propagates", odt_rc, XML_ERROR_NO_MEMORY);
  test::ExpectEqU("ODT handles failed state allocation once", rejected_nothrow_allocations, 1);
  test::ExpectEq("ODT allocation failure creates no pages", book.GetPageCount(), 0);
  test::ExpectTrue("ODT allocation failure creates no chapters", book.GetChapters().empty());
  book.Close();
  test::ExpectEq("ODT reopens after allocation failure", book_parser::Open(&book), 0);
  test::ExpectEq("ODT recovered chapter count", (int)book.GetChapters().size(), 2);
  book.Close();

  const std::string plain = "Plain recovery paragraph.\n";
  rejected_nothrow_allocations = 0;
  reject_nothrow_allocations = true;
  const int plain_rc = plain_parser::ParseBuffer(&book, plain, false);
  reject_nothrow_allocations = false;
  test::ExpectEq("plain state allocation failure propagates", plain_rc, 1);
  test::ExpectEqU("plain handles failed state allocation once", rejected_nothrow_allocations, 1);
  test::ExpectEq("plain allocation failure creates no pages", book.GetPageCount(), 0);
  test::ExpectTrue("plain allocation failure creates no chapters", book.GetChapters().empty());
  test::ExpectEq("plain parses after allocation failure", plain_parser::ParseBuffer(&book, plain, false), 0);
  test::ExpectStrContains("plain recovery preserves text", BookText(&book).c_str(),
                         "Plain recovery paragraph.");
  test::ExpectEq("plain recovery preserves short pagination", book.GetPageCount(), 1);
  test::ExpectTrue("plain recovery keeps heuristic navigation disabled", book.GetChapters().empty());
  book.Close();
}

void TestCoverHeaderPreflight() {
  const char *folder = getenv("TEST_COVER_READING_DIR");
  test::ExpectTrue("cover fixtures exist", folder != nullptr);
  BookContext ctx;
  Book book(ctx);
  struct ValidCase {
    const char *name;
    int limit, width, height;
    u16 pixel;
  };
  const ValidCase valid[] = {
      {"red.png", 2048, 2, 2, 0xf800},
      {"black.gif", 2048, 1, 1, 0x0000},
      {"green.jpg", 2048, 1, 1, 0x07e0},
      {"boundary.png", 2048, 85, 1, 0xf800},
      {"over-width.png", 0, 85, 1, 0xf800},
      {"over-height.png", -1, 1, 115, 0xf800},
  };
  auto read_image = [folder](const char *name) {
    const std::string path = std::string(folder) + "/" + name;
    FILE *fp = fopen(path.c_str(), "rb");
    test::ExpectTrue("image fixture opens", fp != nullptr);
    std::vector<unsigned char> data;
    int byte;
    while ((byte = fgetc(fp)) != EOF)
      data.push_back(static_cast<unsigned char>(byte));
    test::ExpectTrue("image fixture reads", !ferror(fp));
    test::ExpectEq("image fixture closes", fclose(fp), 0);
    return data;
  };
  for (const auto &row : valid) {
    const std::vector<unsigned char> data = read_image(row.name);
    cover_decode_calls = 0;
    test::ExpectTrue("accepted cover decodes", cover_decode_utils::DecodeImageToCoverThumb(
        &book, data.data(), data.size(), row.limit));
    test::ExpectEqU("accepted cover invokes actual decoder", cover_decode_calls, 1);
    test::ExpectEq("cover width preserved", book.coverWidth, row.width);
    test::ExpectEq("cover height preserved", book.coverHeight, row.height);
    for (int i = 0; i < book.coverWidth * book.coverHeight; ++i)
      test::ExpectEq("cover RGB565 pixels preserved", book.coverPixels[i], row.pixel);
  }
  u16 *const previous = book.coverPixels;
  const int previous_width = book.coverWidth;
  const int previous_height = book.coverHeight;
  const std::vector<u16> previous_pixels(previous, previous + previous_width * previous_height);
  const char *rejected[] = {"corrupt-header", "zero-width.gif", "zero-height.gif",
                            "over-width.png", "over-height.png", "corrupt-body.png"};
  for (const char *name : rejected) {
    const std::vector<unsigned char> data = read_image(name);
    cover_decode_calls = 0;
    test::ExpectFalse("rejected image leaves existing cover", cover_decode_utils::DecodeImageToCoverThumb(
        &book, data.data(), data.size()));
    test::ExpectTrue("rejection preserves cover ownership", book.coverPixels == previous);
    test::ExpectEq("rejection preserves width", book.coverWidth, previous_width);
    test::ExpectEq("rejection preserves height", book.coverHeight, previous_height);
    test::ExpectTrue("rejection preserves every previous pixel",
                    std::equal(previous_pixels.begin(), previous_pixels.end(), book.coverPixels));
    test::ExpectEqU("rejected header never enters decode; bad body still does",
                    cover_decode_calls, !strcmp(name, "corrupt-body.png") ? 1 : 0);
  }
}

void TestFb2NestedNavigation() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(TEST_FIXTURES_DIR "/books");
  book.SetFileName("chapters.fb2");
  book.format = FORMAT_UNDEF;
  test::ExpectEq("nested FB2 opens", book_parser::Open(&book), 0);
  test::ExpectGt("nested FB2 creates pages", book.GetPageCount(), 0);
  const std::vector<ChapterEntry> &chapters = book.GetChapters();
  test::ExpectEq("nested FB2 has exactly three sections", (int)chapters.size(), 3);
  const char *titles[] = {"Chapter One", "Section 1.1", "Chapter Two"};
  const int levels[] = {0, 1, 0};
  for (size_t i = 0; i < 3; ++i) {
    test::ExpectStrEq("FB2 section label", chapters[i].title.c_str(), titles[i]);
    test::ExpectEq("FB2 section nesting resets", (int)chapters[i].level, levels[i]);
  }
  book.Close();
}

void TestOpenErrorMessages() {
  test::ExpectStrEq("corrupt books have short tag", BookOpenErrorTag(BOOK_ERR_CORRUPT), "corrupt_or_empty_book");
  test::ExpectStrEq("corrupt books have friendly text", DescribeBookOpenError(BOOK_ERR_CORRUPT), "error: corrupt or empty book");
  test::ExpectTrue("unknown errors have no short tag", BookOpenErrorTag(253) == nullptr);
  test::ExpectTrue("unknown errors fall back to numeric formatting", DescribeBookOpenError(253) == nullptr);
}

void TestEpubMetadataOpenCloseRecovery() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(TEST_FIXTURES_DIR "/books");
  book.SetFileName("basic.epub");
  book.format = FORMAT_EPUB;

  test::ExpectEq("EPUB metadata dispatch", book_parser::Index(&book), 0);
  test::ExpectStrEq("indexed title", book.GetTitle(), "Basic EPUB Fixture");
  test::ExpectStrEq("indexed author", book.GetAuthor().c_str(), "3dslibris Test");
  test::ExpectEq("metadata indexing does not paginate", book.GetPageCount(), 0);
  test::ExpectTrue("metadata indexing does not create chapters", book.GetChapters().empty());
  test::ExpectEq("repeat metadata index", book_parser::Index(&book), 0);
  test::ExpectEq("repeat index still has no pages", book.GetPageCount(), 0);

  test::ExpectEq("fulltext dispatch after metadata", book_parser::Open(&book), 0);
  test::ExpectGt("fulltext dispatch paginates", book.GetPageCount(), 0);
  test::ExpectStrEq("metadata title survives fulltext dispatch", book.GetTitle(), "Basic EPUB Fixture");
  test::ExpectStrEq("metadata author survives fulltext dispatch", book.GetAuthor().c_str(), "3dslibris Test");
  const u16 pages = book.GetPageCount();
  const std::vector<ChapterEntry> chapters = book.GetChapters();
  test::ExpectEq("dispatch preserves both EPUB navigation labels", (int)chapters.size(), 2);
  test::ExpectStrEq("first EPUB label", chapters[0].title.c_str(), "Chapter One");
  test::ExpectStrEq("second EPUB label", chapters[1].title.c_str(), "Chapter Two");
  book.Close();
  test::ExpectEq("close clears paginated pages", book.GetPageCount(), 0);
  test::ExpectTrue("close clears navigation", book.GetChapters().empty());

  test::ExpectEq("reopen dispatch", book_parser::Open(&book), 0);
  test::ExpectEq("reopen does not append pages", book.GetPageCount(), pages);
  test::ExpectEq("reopen does not append chapters", (int)book.GetChapters().size(), 2);
  for (size_t i = 0; i < chapters.size(); ++i) {
    test::ExpectEq("reopen chapter page stable", book.GetChapters()[i].page, chapters[i].page);
    test::ExpectStrEq("reopen chapter label stable", book.GetChapters()[i].title.c_str(), chapters[i].title.c_str());
  }
  book.Close();
  book.SetFileName("missing-audit-dispatch.epub");
  test::ExpectTrue("missing EPUB dispatch returns error", book_parser::Open(&book) != 0);
  test::ExpectEq("failed dispatch exposes no stale pages", book.GetPageCount(), 0);
  test::ExpectTrue("failed dispatch exposes no stale chapters", book.GetChapters().empty());
  book.Close();
  book.SetFileName("basic.epub");
  test::ExpectEq("dispatch recovers after open failure", book_parser::Open(&book), 0);
  test::ExpectEq("recovery restores original page count", book.GetPageCount(), pages);
  book.Close();
}



struct CancelReporter : IStatusReporter {
  bool requested=false;
  void PrintStatus(const char *) override {}
  void PrintStatus(std::string) override {}
  bool ShouldAbortWork() const override { return requested; }
};
void TestCancelledOpenAndRecovery() {
  Text text; CancelReporter reporter; BookContext ctx;
  ctx.text=&text; ctx.status_reporter=&reporter; Book book(ctx);
  for (int flags=0; flags<4; ++flags) {
    reporter.requested=(flags & 1) != 0;
    book.ClearOpenAbortRequest();
    if (flags & 2) book.RequestAbortOpen();
    assert(open_cancel_poll::Poll(&book, &reporter, "test") == (flags != 0));
  }
  assert(open_cancel_poll::Poll(nullptr, &reporter, "test"));
  reporter.requested=false;
  assert(!open_cancel_poll::Poll(nullptr, &reporter, "test"));
  assert(!open_cancel_poll::Poll(nullptr, nullptr, "test"));
  const char *names[]={"basic.txt", "basic.fb2", "basic.epub"};
  book.SetFolderName(TEST_FIXTURES_DIR "/books");
  for (const char *name : names) {
    book.SetFileName(name); book.format=std::string(name) == "basic.epub" ? FORMAT_EPUB : FORMAT_UNDEF;
    book.PrepareForOpen(); book.RequestAbortOpen();
    test::ExpectEq("prepared parser respects book cancellation", book_parser::OpenPrepared(&book), BOOK_ERR_CANCELLED);
    book.Close(); assert(book.GetPageCount() == 0 && !book.IsOpenAbortRequested());
    reporter.requested=true; book.PrepareForOpen();
    test::ExpectEq("prepared parser respects application cancellation", book_parser::OpenPrepared(&book), BOOK_ERR_CANCELLED);
    book.Close(); reporter.requested=false;
    test::ExpectEq("normal open recovers after cancellation", book_parser::Open(&book), 0);
    assert(book.GetPageCount() > 0 && !BookText(&book).empty());
    book.Close();
  }
}

// A saved position beyond the end opens at the last page.
void TestSavedPositionPastTheEnd() {
  Text text; text.display.width=240; text.display.height=240;
  BookContext ctx; ctx.text=&text; Book book(ctx);
  const std::string folder = getenv("TEST_CBZ_READING_DIR");
  std::ofstream out(folder + "/long.txt");
  for (int i = 0; i < 400; ++i) out << "Line " << i << " of a longer text.\n";
  out.close();
  book.SetFolderName(folder.c_str()); book.SetFileName("long.txt");
  assert(book_parser::Open(&book) == 0);
  const int count = book.GetPageCount();
  assert(count > 1);
  for (int saved : {count - 1, count, count + 1, count + 100}) {
    book.Close(); book.SetPosition(saved);
    assert(book_parser::Open(&book) == 0);
    test::ExpectEq("saved position past the end", book.GetPosition(), count - 1);
  }
  book.Close();
}

// The relayout of a closed book reads its place from the Book before opening:
// Close() must keep it, and opening fewer pages clamps the position.
void TestClosedBookKeepsItsSavedPlace() {
  Text text; text.display.width=240; text.display.height=240;
  BookContext ctx; ctx.text=&text; Book book(ctx);
  const std::string folder = getenv("TEST_CBZ_READING_DIR");
  std::ofstream out(folder + "/sizes.txt");
  for (int i = 0; i < 400; ++i) out << "Line " << i << " of a longer text.\n";
  out.close();
  book.SetFolderName(folder.c_str()); book.SetFileName("sizes.txt");
  test::ExpectEq("new book has no layout total", book.GetLayoutPageCount(), 0);
  text.SetPixelSize(20);
  assert(book_parser::Open(&book) == 0);
  const int large = book.GetPageCount();
  book.SetPosition(large - 2);
  book.GetBookmarks().push_back((u16)(large - 1));
  book.SetLayoutPageCount(large);
  book.Close();
  test::ExpectEq("closed position", book.GetPosition(), large - 2);
  test::ExpectEq("closed total", book.GetLayoutPageCount(), large);
  assert(book.GetBookmarks() == std::list<u16>{(u16)(large - 1)});
  text.SetPixelSize(8);
  assert(book_parser::Open(&book) == 0);
  const int small = book.GetPageCount();
  assert(small < large - 2);
  test::ExpectEq("clamped by opening", book.GetPosition(), small - 1);
  test::ExpectEq("opening leaves the total", book.GetLayoutPageCount(), large);
  book.Close();
}

void TestCbzReadPageZoomCloseAndReopen() {
  const char *folder=getenv("TEST_CBZ_READING_DIR"); assert(folder);
  Text text; text.display.width=240; text.display.height=240;
  std::vector<u16> top(240 * 400 + 2, 0xbeef), bottom(240 * 320 + 2, 0xbeef);
  text.screentop=top.data()+1; text.screenbottom=bottom.data()+1;
  BookContext ctx; ctx.text=&text; Book book(ctx);
  book.SetFolderName(folder); book.SetFileName("first.cbz");
  book.format=FORMAT_CBZ; // LibraryController supplies the format before opening.
  test::ExpectEq("CBZ opens through Book parser dispatch", book_parser::Open(&book), 0);
  assert(book.IsCbz() && book.GetPageCount() == 3);
  assert(book.GetChapters().size() == 1 && book.GetChapters()[0].page == 1);
  assert(book.GetChapters()[0].title == "Blue chapter");
  book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 200 * 240 + 120] == 0xf800 && "first naturally sorted page is red");
  assert(book_renderer::ChangeFixedLayoutZoom(&book, 1));
  assert(book_renderer::TranslateFixedLayoutViewport(&book, .1f, .1f));
  book_renderer::SetFixedLayoutViewportInteraction(&book, true);
  book_renderer::DrawCurrentView(&book, &text);
  book_renderer::SetFixedLayoutViewportInteraction(&book, false);
  book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 200 * 240 + 120] == 0xf800 && "zoom/pan retains requested page pixels");
  book.SetPosition(1); book_renderer::ResetFixedLayoutViewportForNavigation(&book);
  book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 200 * 240 + 120] == 0x001f && "page turn replaces red with blue");
  text.printed_strings.clear();
  book.SetPosition(2); book_renderer::DrawCurrentView(&book, &text);
  assert(std::find(text.printed_strings.begin(), text.printed_strings.end(), "image decode failed") != text.printed_strings.end());
  book.SetPosition(0); book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 200 * 240 + 120] == 0xf800);
  // Suspend-style reset must close the retained ZIP handle. A subsequent
  // read observes the missing path rather than the still-open old descriptor.
  book.ResetCbzTransientViewState();
  const std::string original=std::string(folder) + "/first.cbz", moved=original + ".moved";
  assert(rename(original.c_str(), moved.c_str()) == 0);
  text.printed_strings.clear();
  book.SetPosition(1); book_renderer::DrawCurrentView(&book, &text);
  assert(std::find(text.printed_strings.begin(), text.printed_strings.end(), "CBZ page unavailable") != text.printed_strings.end());
  assert(rename(moved.c_str(), original.c_str()) == 0);
  book.ResetCbzTransientViewState(); book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 200 * 240 + 120] == 0x001f);
  assert(top.front() == 0xbeef && top.back() == 0xbeef);
  assert(bottom.front() == 0xbeef && bottom.back() == 0xbeef);
  book.Close(); assert(book.GetPageCount() == 0 && book.GetChapters().empty());
  book.SetFileName("second.cbz");
  assert(book_parser::Open(&book) == 0 && book.GetPageCount() == 1 && book.GetChapters().empty());
  book.SetPosition(0); book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 200 * 240 + 120] == 0x07e0 && "another archive cannot reuse earlier page pixels");
  book.Close(); book.SetFileName("first.cbz");
  assert(book_parser::Open(&book) == 0 && book.GetPageCount() == 3 && book.GetChapters().size() == 1);
  book.SetPosition(0); book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 200 * 240 + 120] == 0xf800);
  book.Close(); book.SetFileName("missing.cbz");
  assert(book_parser::Open(&book) != 0 && book.GetPageCount() == 0);
  book.Close();
}

// HOME, lid and library reopening drop the decoded page but not the framing.
void TestCbzZoomFramingSurvivesTransientReset() {
  Text text; text.display.width=240; text.display.height=240;
  std::vector<u16> top(240 * 400, 0), bottom(240 * 320, 0);
  text.screentop=top.data(); text.screenbottom=bottom.data();
  text.capture_rendered_text=true;
  BookContext ctx; ctx.text=&text; Book book(ctx);
  book.SetFolderName(getenv("TEST_CBZ_READING_DIR")); book.SetFileName("first.cbz");
  book.format=FORMAT_CBZ;
  assert(book_parser::Open(&book) == 0);
  // The last rectangle on the bottom screen outlines the visible part.
  const auto draw = [&]() {
    text.screenbottom_dirty = true; // redraw the whole preview
    text.rendered_rects.clear();
    book_renderer::DrawCurrentView(&book, &text);
    assert(!text.rendered_rects.empty());
    const auto &r = text.rendered_rects.back();
    return std::vector<int>{(int)r.x0, (int)r.y0, (int)r.x1, (int)r.y1};
  };
  draw();
  assert(book_renderer::ChangeFixedLayoutZoom(&book, 3));
  const std::vector<int> centred = draw();
  assert(book_renderer::TranslateFixedLayoutViewport(&book, -1.0f, -1.0f));
  const std::vector<int> panned = draw();
  assert(panned != centred);
  book.ResetCbzTransientViewState();
  assert(draw() == panned && "reset keeps the zoomed framing");

  // A page turn starts at the reading corner, a new opening at the centre.
  book.SetPosition(1); book_renderer::ResetFixedLayoutViewportForNavigation(&book);
  const std::vector<int> turned = draw();
  assert(book_renderer::TranslateFixedLayoutViewport(&book, -1.0f, -1.0f));
  assert(draw() == turned && "page turn starts top left");
  book.Close(); assert(book_parser::Open(&book) == 0);
  book.SetPosition(0); draw();
  assert(book_renderer::ChangeFixedLayoutZoom(&book, 3));
  assert(draw() == centred && "new opening starts centred");
  book.Close();
}

void TestDjvuReadPageZoomCloseAndReopen() {
  const char *folder=getenv("TEST_DJVU_READING_DIR"); assert(folder);
  Text text; text.display.width=240; text.display.height=240;
  std::vector<u16> top(240 * 400 + 2, 0xbeef), bottom(240 * 320 + 2, 0xbeef);
  text.screentop=top.data()+1; text.screenbottom=bottom.data()+1;
  BookContext ctx; ctx.text=&text; Book book(ctx);
  assert(app_flow_utils::DetectBookFormat("A Scan.DJVU") == FORMAT_CBZ);
  assert(app_flow_utils::DetectBookFormat("scan.djv") == FORMAT_CBZ);
  book.SetFolderName(folder); book.SetFileName("multipage.djvu");
  book.format=FORMAT_CBZ; // LibraryController supplies the format before opening.
  test::ExpectEq("DjVu opens through Book parser dispatch", book_parser::Open(&book), 0);
  assert(book.IsCbz() && book.GetPageCount() == 3 && book.GetChapters().empty());
  const int mid=1 + 200 * 240 + 120;
  const auto channel=[&](int y,int x,int shift,int bits) { return (top[1 + y * 240 + x] >> shift) & ((1 << bits) - 1); };
  // Page 1 (bitonal): white paper with a black block upper-left. The page is
  // fit to the 240 px width (scale 1.2), centred in 400 rows (y offset 20).
  book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 116 * 240 + 72] == 0x0000 && "block is black");
  assert(top[1 + 116 * 240 + 200] == 0xffff && "paper is white");
  assert(book_renderer::ChangeFixedLayoutZoom(&book, 1));
  assert(book_renderer::TranslateFixedLayoutViewport(&book, .1f, .1f));
  book_renderer::SetFixedLayoutViewportInteraction(&book, true);
  book_renderer::DrawCurrentView(&book, &text);
  book_renderer::SetFixedLayoutViewportInteraction(&book, false);
  book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 5 * 240 + 120] != 0xbeef && "zoomed redraw still paints the screen");
  // Page 2 (colour, IW44): red upper half, blue lower half.
  book.SetPosition(1); book_renderer::ResetFixedLayoutViewportForNavigation(&book);
  book_renderer::DrawCurrentView(&book, &text);
  assert(channel(120,120,11,5) > 20 && channel(120,120,0,5) < 10 && "page 2 upper half is red");
  assert(channel(280,120,0,5) > 20 && channel(280,120,11,5) < 10 && "page 2 lower half is blue");
  // Page 3 (bitonal, mostly black).
  book.SetPosition(2); book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 60 * 240 + 20] == 0x0000 && "page 3 is black outside its window");
  assert(top[1 + 250 * 240 + 120] == 0xffff && "page 3 window is white");
  // Suspend-style reset drops the document; a missing file is reported on the
  // next draw instead of reusing an old handle, and recovers once it is back.
  book.ResetCbzTransientViewState();
  const std::string original=std::string(folder) + "/multipage.djvu", moved=original + ".moved";
  assert(rename(original.c_str(), moved.c_str()) == 0);
  text.printed_strings.clear();
  book.SetPosition(1); book_renderer::DrawCurrentView(&book, &text);
  assert(std::find(text.printed_strings.begin(), text.printed_strings.end(), "DjVu page unavailable") != text.printed_strings.end());
  assert(rename(moved.c_str(), original.c_str()) == 0);
  book.ResetCbzTransientViewState(); book_renderer::DrawCurrentView(&book, &text);
  assert(channel(120,120,11,5) > 20 && "page 2 renders again after the file returns");
  assert(top.front() == 0xbeef && top.back() == 0xbeef);
  assert(bottom.front() == 0xbeef && bottom.back() == 0xbeef);
  book.Close(); assert(book.GetPageCount() == 0);
  // Cover: first page at thumbnail size, aspect preserved (200x300 -> 77x115).
  assert(djvu_parser::ExtractCover(&book, std::string(folder) + "/multipage.djvu") == 0);
  assert(book.coverPixels && book.coverWidth > 0 && book.coverWidth <= 85 && book.coverHeight == 115);
  assert(book.coverPixels[(book.coverHeight / 4) * book.coverWidth + book.coverWidth / 5] == 0x0000);
  // Damaged and unsupported files fail with a clean error, then recover.
  book.SetFileName("indirect.djvu");
  test::ExpectEq("indirect DjVu is unsupported", book_parser::Open(&book), BOOK_ERR_UNSUPPORTED);
  assert(book.GetPageCount() == 0); book.Close();
  book.SetFileName("garbage.djvu");
  test::ExpectEq("garbage DjVu is corrupt", book_parser::Open(&book), BOOK_ERR_CORRUPT);
  book.Close(); book.SetFileName("missing.djvu");
  assert(book_parser::Open(&book) != 0 && book.GetPageCount() == 0);
  book.Close(); book.SetFileName("truncated.djvu");
  const int truncated=book_parser::Open(&book);
  if (truncated == 0) {
    // Open may succeed on a cut file; drawing the damaged page must not crash.
    for (int page = 0; page < book.GetPageCount(); ++page) {
      book.SetPosition(page); book_renderer::DrawCurrentView(&book, &text);
    }
  } else {
    test::ExpectEq("truncated DjVu is corrupt", truncated, BOOK_ERR_CORRUPT);
  }
  book.Close(); book.SetFileName("bitonal.djvu");
  assert(book_parser::Open(&book) == 0 && book.GetPageCount() == 1);
  book.SetPosition(0); book_renderer::DrawCurrentView(&book, &text);
  assert(top[1 + 116 * 240 + 72] == 0x0000);
  book.Close();
  (void)mid;
}

void TestDecodeCp1252() {
  const std::string raw = std::string("caf") + "\xE9" + " y " + "\x97" + " fin";
  bool used_utf8_guess = true;
  bool used_legacy_guess = true;
  const std::string decoded =
      mobi_text_decode::DecodeBytesToUtf8(raw, 1252, &used_utf8_guess,
                                          &used_legacy_guess);

  test::ExpectStrEq("cp1252 decode", decoded.c_str(), "caf\xC3\xA9 y \xE2\x80\x94 fin");
  test::ExpectFalse("cp1252 used_utf8_guess", used_utf8_guess);
  test::ExpectFalse("cp1252 used_legacy_guess", used_legacy_guess);
}

std::vector<std::string> CacheFiles(const std::string &folder) {
  DIR *dir = opendir(folder.c_str());
  test::ExpectTrue("cache directory is readable", dir != nullptr);
  std::vector<std::string> files;
  while (dirent *entry = readdir(dir)) {
    const std::string name = entry->d_name;
    // path.bak is the previous generation kept for in-place rewrites.
    const bool spare =
        name.size() > 4 && name.compare(name.size() - 4, 4, ".bak") == 0;
    if (name[0] != '.' && !spare)
      files.push_back(folder + "/" + name);
  }
  closedir(dir);
  return files;
}

std::string ReadFileBytes(const std::string &path) {
  FILE *fp = fopen(path.c_str(), "rb");
  test::ExpectTrue("source fixture exists", fp != nullptr);
  std::string data;
  char buffer[4096];
  size_t length;
  while ((length = fread(buffer, 1, sizeof(buffer), fp)) != 0)
    data.append(buffer, length);
  test::ExpectFalse("fixture read has no I/O error", ferror(fp));
  test::ExpectEq("fixture read closes", fclose(fp), 0);
  return data;
}

void WriteFileBytes(const std::string &path, const std::string &data) {
  FILE *fp = fopen(path.c_str(), "wb");
  test::ExpectTrue("fixture opens for replacement", fp != nullptr);
  test::ExpectTrue("fixture replacement writes all bytes",
                   fwrite(data.data(), 1, data.size(), fp) == data.size());
  test::ExpectEq("fixture replacement closes", fclose(fp), 0);
}

typedef std::vector<std::vector<u32>> PageData;

PageData CapturePageData(Book *book) {
  PageData data;
  for (int i = 0; i < book->GetPageCount(); ++i) {
    Page *page = book->GetPage(i);
    data.push_back(std::vector<u32>());
    if (page->GetLength() > 0)
      data.back().assign(page->GetBuffer(), page->GetBuffer() + page->GetLength());
  }
  return data;
}

PageData ImagePagesWithoutResourceIds(Book *book) {
  PageData data = CapturePageData(book);
  for (auto &page : data) {
    for (size_t i = 0; i + 1 < page.size(); ++i) {
      if (page[i] == TEXT_IMAGE)
        page[++i] = 0;
    }
  }
  return data;
}

#include "page_alignment_rendering_cases.h"
#include "inline_rgb565_cases.h"

// Exercise the real token consumer; the Text spy records the selected face,
// not a second implementation of the style-token state machine.
void TestPageFontFaceTransitions() {
  const u32 tokens[] = {
      'A', TEXT_BOLD_ON, TEXT_BOLD_ON, 'B', TEXT_ITALIC_ON, 'C',
      TEXT_BOLD_OFF, TEXT_BOLD_OFF, 'D', TEXT_MONO_ON, 'E',
      TEXT_BOLD_ON, 'F', TEXT_ITALIC_OFF, 'G', TEXT_BOLD_OFF, 'H',
      TEXT_MONO_OFF, TEXT_ITALIC_OFF, 'I', TEXT_BOLD_ON, 'J',
      TEXT_SCREEN_BREAK, 'K', TEXT_BOLD_OFF, 'L',
      TEXT_MONO_ON, TEXT_ITALIC_ON, 'M'};
  const u8 styles[] = {
      TEXT_STYLE_REGULAR, TEXT_STYLE_BOLD, TEXT_STYLE_BOLDITALIC,
      TEXT_STYLE_ITALIC, TEXT_STYLE_MONO_ITALIC, TEXT_STYLE_MONO_BOLDITALIC,
      TEXT_STYLE_MONO_BOLD, TEXT_STYLE_MONO, TEXT_STYLE_REGULAR,
      TEXT_STYLE_BOLD, TEXT_STYLE_BOLD, TEXT_STYLE_REGULAR,
      TEXT_STYLE_MONO_ITALIC};
  for (unsigned char orientation = 0; orientation < 3; ++orientation) {
    Text text;
    text.capture_rendered_text = true;
    text.landscape = orientation == 2;
    std::vector<u16> left(400 * 400), right(400 * 400);
    text.screentop = left.data();
    text.screenbottom = right.data();
    BookContext ctx;
    ctx.text = &text;
    ctx.orientation = &orientation;
    Book book(ctx);
    Page page(&book);
    page.SetBuffer(tokens, sizeof(tokens) / sizeof(tokens[0]));
    page.Draw(&text);
    test::ExpectEqU("style tokens are consumed, not printed", text.rendered_glyphs.size(), 13);
    u16 *first = orientation == 1 ? text.screenbottom : text.screentop;
    u16 *second = orientation == 1 ? text.screentop : text.screenbottom;
    for (size_t i = 0; i < 13; ++i) {
      const auto &glyph = text.rendered_glyphs[i];
      test::ExpectEqU("style changes preserve glyph order", glyph.codepoint, 'A' + i);
      test::ExpectEq("all eight font faces and resets", glyph.style, styles[i]);
      test::ExpectTrue("font face survives a forced screen break", glyph.screen == (i < 10 ? first : second));
      test::ExpectEq("tokens do not advance the pen", glyph.x, 12 + 8 * (i < 10 ? i : i - 10));
      test::ExpectEq("font face tokens preserve baseline", glyph.y, 24);
    }
    text.rendered_glyphs.clear();
    const u32 fresh[] = {'Z'};
    page.SetBuffer(fresh, 1);
    page.Draw(&text);
    test::ExpectEqU("second draw prints one glyph", text.rendered_glyphs.size(), 1);
    test::ExpectEq("font face state resets on every page draw", text.rendered_glyphs[0].style, TEXT_STYLE_REGULAR);
  }
}

struct ImageRenderSnapshot {
  std::vector<std::vector<u16>> frames;
  std::vector<std::string> glyphs;
};

ImageRenderSnapshot RenderImagePages(Book *book, Text *text) {
  ImageRenderSnapshot result;
  std::vector<u16> left(400 * 400 + 2), right(400 * 400 + 2);
  text->screentop = left.data() + 1;
  text->screenbottom = right.data() + 1;
  std::map<int, int> red_rows;
  int painted_screens[2] = {0, 0};
  for (int page = 0; page < book->GetPageCount(); ++page) {
    std::fill(left.begin(), left.end(), 0);
    std::fill(right.begin(), right.end(), 0);
    left.front() = left.back() = right.front() = right.back() = 0xbeef;
    text->screen = text->screentop;
    text->rendered_glyphs.clear();
    book->GetPage(page)->Draw(text);
    test::ExpectTrue("inline draw respects framebuffer guards",
        left.front() == 0xbeef && left.back() == 0xbeef &&
        right.front() == 0xbeef && right.back() == 0xbeef);
    for (int screen = 0; screen < 2; ++screen) {
      const u16 *pixels = screen == 0 ? text->screentop : text->screenbottom;
      result.frames.emplace_back(pixels, pixels + 400 * 400);
      for (int y = 0; y < 400; ++y) {
        int red = 0;
        for (int x = 0; x < 400; ++x)
          if (pixels[y * 400 + x] == 0xf800) ++red;
        if (red) { ++red_rows[red]; ++painted_screens[screen]; }
      }
    }
    for (const auto &glyph : text->rendered_glyphs) {
      char position[96];
      snprintf(position, sizeof(position), "%d:%d:%d:%d:%u", page,
          glyph.screen == text->screentop ? 0 : 1, glyph.x, glyph.y,
          (unsigned)glyph.codepoint);
      result.glyphs.push_back(position);
    }
  }
  // Three occurrences of each 160x32 red image: native, 40x8, and 80x16.
  // These literal pixel counts are independent of layout/planning helpers.
  test::ExpectEq("40px occurrences retain eight red rows each", red_rows[40], 24);
  test::ExpectEq("80px occurrences retain sixteen red rows each", red_rows[80], 48);
  test::ExpectEq("unconstrained occurrences retain native width", red_rows[160], 96);
  test::ExpectEq("no unexpected scaled image width", (int)red_rows.size(), 3);
  test::ExpectTrue("actual images reach both physical screens", painted_screens[0] && painted_screens[1]);
  test::ExpectFalse("following text is drawn", result.glyphs.empty());
  text->screen = text->screentop = text->screenbottom = nullptr;
  return result;
}

bool LoadImagePageCache(Book *book, const std::string &path) {
  const BookParseDeps deps = BuildBookParseDeps(book);
  const auto &l = deps.layout;
  const auto params = page_cache_utils::BuildLayoutParams(
      path.c_str(), l.pixel_size, l.linespacing, deps.paragraph_spacing,
      deps.paragraph_indent, deps.orientation, l.margin_left, l.margin_right,
      l.margin_top, l.margin_bottom, l.regular_font_path.c_str());
  epub_page_cache::LoadSession session;
  auto result = session.Begin(
      book, epub_page_cache::CachePath(book, path.c_str(), params));
  while (result == epub_page_cache::LoadSession::Pending)
    result = session.Step();
  return result == epub_page_cache::LoadSession::Complete;
}

void TestRepeatedInlineImageWidthsAndCachedDraw() {
  const char *folder = getenv("TEST_INLINE_IMAGE_READING_DIR");
  test::ExpectTrue("inline-image fixture directory configured", folder != nullptr);
  for (unsigned char orientation = 0; orientation < 3; ++orientation) {
    Text text;
    text.capture_rendered_text = true;
    text.landscape = orientation == 2;
    text.display.width = text.landscape ? 400 : 240;
    text.display.height = 400; // The stub's buffer stride; actual logical height comes from orientation.
    BookContext ctx; ctx.text = &text; ctx.orientation = &orientation;
    const std::string cache_dir = std::string(folder) + "/cache/" + std::to_string(orientation);
    test::ExpectEq("create isolated image cache", mkdir(cache_dir.c_str(), 0700), 0);
    epub_page_cache::SetCacheDirForTest(cache_dir.c_str());
    Book separate(ctx); separate.SetFolderName(folder); separate.SetFileName("separate.epub");
    separate.format = FORMAT_EPUB; // LibraryController supplies the format before dispatch.
    test::ExpectEq("open independent-image control", book_parser::Open(&separate), 0);
    test::ExpectEqU("control has three identical-byte resources", separate.GetInlineImageCount(), 3);
    const PageData expected_pages = ImagePagesWithoutResourceIds(&separate);
    const std::vector<ChapterEntry> chapters = separate.GetChapters();
    const ImageRenderSnapshot expected = RenderImagePages(&separate, &text);
    for (const std::string &file : CacheFiles(cache_dir))
      test::ExpectEq("remove the control book cache", remove(file.c_str()), 0);
    Book shared(ctx); shared.SetFolderName(folder); shared.SetFileName("shared.epub");
    shared.format = FORMAT_EPUB;
    test::ExpectEq("open repeated-image fixture", book_parser::Open(&shared), 0);
    test::ExpectEqU("repeated src still deduplicates resource", shared.GetInlineImageCount(), 1);
    for (int screen = 0; screen < 2; ++screen) {
      const int authored[] = {40, 80, 0};
      const int expected_width[] = {40, 80, 160};
      const int expected_height[] = {8, 16, 32};
      for (int i = 0; i < 3; ++i) {
        InlineImageLayoutPlan plan{};
        test::ExpectTrue("plan real metadata for this occurrence",
            shared.PlanInlineImageLayout(&text, 0, screen, text.margin.left,
                text.margin.top + text.GetHeight(), false,
                INLINE_IMAGE_CONTEXT_LEADING_PARAGRAPH, &plan, authored[i]));
        test::ExpectEq("occurrence width does not inherit resource history", plan.draw_width, expected_width[i]);
        test::ExpectEq("occurrence preserves aspect ratio", plan.draw_height, expected_height[i]);
      }
    }
    test::ExpectTrue("resource aliasing cannot change pagination", ImagePagesWithoutResourceIds(&shared) == expected_pages);
    const ImageRenderSnapshot cold = RenderImagePages(&shared, &text);
    test::ExpectTrue("aliasing cannot change image pixels or positions", cold.frames == expected.frames);
    test::ExpectTrue("aliasing cannot move following text", cold.glyphs == expected.glyphs);
    test::ExpectEq("all fixture TOC targets survive", (int)shared.GetChapters().size(), 3);
    for (size_t i = 0; i < chapters.size(); ++i) {
      test::ExpectEq("TOC pages independent of resource sharing", shared.GetChapters()[i].page, chapters[i].page);
      test::ExpectStrEq("TOC labels preserved", shared.GetChapters()[i].title.c_str(), chapters[i].title.c_str());
    }
    const PageData cold_pages = CapturePageData(&shared);
    shared.Close();
    const std::vector<std::string> caches = CacheFiles(cache_dir);
    test::ExpectEq("explicit preparation saves one real image page cache", (int)caches.size(), 1);
    const std::string path = std::string(folder) + "/shared.epub";
    Book warm(ctx); warm.SetFolderName(folder); warm.SetFileName("shared.epub"); warm.format = FORMAT_EPUB;
    test::ExpectTrue("load actual image page cache without parsing", LoadImagePageCache(&warm, path));
    test::ExpectTrue("cache preserves per-occurrence tokens", CapturePageData(&warm) == cold_pages);
    test::ExpectEqU("cache restores deduplicated image registry", warm.GetInlineImageCount(), 1);
    const ImageRenderSnapshot loaded = RenderImagePages(&warm, &text);
    test::ExpectTrue("warm cache draws identical image pixels", loaded.frames == cold.frames);
    test::ExpectTrue("warm cache retains following text positions", loaded.glyphs == cold.glyphs);
    warm.Close();
    std::string obsolete = ReadFileBytes(caches[0]);
    obsolete[4] = 17; obsolete[5] = 0; // Previous pagination could inherit another occurrence's width.
    WriteFileBytes(caches[0], obsolete);
    test::ExpectFalse("reject old EPUB pagination after width correction", LoadImagePageCache(&warm, path));
    test::ExpectEq("reopen reparses obsolete pagination", book_parser::Open(&warm), 0);
    test::ExpectTrue("obsolete image pagination cache is replaced",
                     ReadFileBytes(caches[0])[4] != 17);
    test::ExpectTrue("reparse recreates corrected tokens", CapturePageData(&warm) == cold_pages);
    warm.Close(); separate.Close();
    for (const std::string &cache : CacheFiles(cache_dir))
      test::ExpectEq("remove isolated image cache", remove(cache.c_str()), 0);
    epub_page_cache::SetCacheDirForTest(nullptr);
    printf("PASS: repeated inline image widths, both screens, orientation %u and cache\n", (unsigned)orientation);
  }
}

void ExpectMobiContent(Book *book) {
  ExpectSearch(book, "café & tea");
  ExpectSearch(book, "TOKEN1999 TOKEN2000");
  ExpectSearch(book, "HIDDEN-MOBI", false);
  const std::string content = BookText(book);
  size_t cursor = 0;
  for (unsigned word = 1; word <= 4000; ++word) {
    char expected[16];
    snprintf(expected, sizeof(expected), "TOKEN%04u", word);
    const size_t found = content.find(expected, cursor);
    test::ExpectTrue(expected, found != std::string::npos);
    test::ExpectTrue("every MOBI word appears exactly once",
                     content.find(expected, found + 1) == std::string::npos);
    cursor = found + 9;
  }
  test::ExpectStrContains("MOBI pagination reaches the end", content.c_str(), "MOBIEND");
  test::ExpectStrContains("MOBI decodes UTF-8 and entities", content.c_str(), "café & tea");
  test::ExpectTrue("MOBI excludes script text", content.find("HIDDEN-MOBI") == std::string::npos);
  test::ExpectTrue("MOBI consumes HTML", content.find("<h1>") == std::string::npos);
  test::ExpectGt("MOBI fixture actually spans pages", book->GetPageCount(), 1);
  const char *labels[] = {"Chapter One", "Chapter Two", "Chapter Three", "Chapter Four"};
  const std::vector<ChapterEntry> &chapters = book->GetChapters();
  test::ExpectEq("real MOBI hooks retain all TOC entries", (int)chapters.size(), 4);
  for (size_t i = 0; i < 4; ++i) {
    test::ExpectStrEq("MOBI chapter label", chapters[i].title.c_str(), labels[i]);
    test::ExpectTrue("MOBI chapter targets a readable page", chapters[i].page < book->GetPageCount());
    if (i)
      test::ExpectTrue("MOBI chapters follow the source order", chapters[i].page > chapters[i - 1].page);
  }
}

struct MobiBufferReporter : CancelReporter {
  std::vector<std::string> buffers;
  void PrintStatus(const char *line) override {
    if (line && std::string(line).find("MOBI buffer:") != std::string::npos)
      buffers.push_back(line);
  }
  void PrintStatus(std::string line) override { PrintStatus(line.c_str()); }
#ifdef DSLIBRIS_DEBUG
  size_t Size(const char *phase, const char *name) const {
    const std::string prefix = std::string("MOBI buffer: phase=") + phase + " name=" + name + " ";
    for (const auto &line : buffers) {
      const size_t pos = line.find(prefix);
      if (pos == std::string::npos) continue;
      unsigned long size = 0, capacity = 0;
      test::ExpectEq("diagnostic supplies size and capacity",
          std::sscanf(line.c_str() + pos + prefix.size(), "size=%lu capacity=%lu", &size, &capacity), 2);
      test::ExpectTrue("buffer capacity covers its live bytes", capacity >= size);
      if (std::string(phase).find("released") != std::string::npos)
        test::ExpectEqU("released capacity matches an empty string", capacity, std::string().capacity());
      return size;
    }
    test::ExpectTrue(prefix.c_str(), false);
    return 0;
  }
#endif
};

// Text the paginator puts on a page must also be drawn. The first page of a
// MOBI or ODT started its lines too high and lost its last ones.
// The name of a page cache is a key made from every setting that changes the
// layout. A different name for the same settings throws away the reader's
// caches, so these are fixed values, not recomputed ones.
void TestPageCacheNamesStayTheSame() {
  epub_page_cache::SetCacheDirForTest("/c");
  mobi_page_cache::SetCacheDirForTest("/c");
  fb2_page_cache::SetCacheDirForTest("/c");
  std::string names;
  for (int variant = 0; variant < 8; ++variant) {
    Text text;
    int align = variant == 1 ? 2 : 0;
    bool no_images = variant == 2, hyphenation = variant == 3;
    bool indent = variant != 4, block = variant != 5, horizontal = variant != 6;
    BookContext ctx;
    ctx.text = &text;
    ctx.text_align_mode = &align;
    ctx.disable_ebook_images = &no_images;
    ctx.hyphenation = &hyphenation;
    ctx.publisher_text_indent = &indent;
    ctx.publisher_block_margins = &block;
    ctx.publisher_horizontal_margins = &horizontal;
    Book book(ctx);
    book.SetLanguage("es");
    book.SetMobiLineWrapFix(variant == 7);
    page_cache_utils::PageCacheLayoutParams params;
    params.file_size = 1234;
    params.file_mtime = 5678;
    params.pixel_size = 12;
    params.regular_font = "font.ttf";
    names += epub_page_cache::CachePath(&book, "/no/a.epub", params) + "\n";
    names += fb2_page_cache::CachePath(&book, "/no/a.fb2", params) + "\n";
    names += mobi_page_cache::CachePath(&book, "/no/a.mobi", params) + "\n";
  }
  epub_page_cache::SetCacheDirForTest(nullptr);
  mobi_page_cache::SetCacheDirForTest(nullptr);
  fb2_page_cache::SetCacheDirForTest(nullptr);
  const char *expected = 
      "/c/16a30252ba59e251.epc\n"
      "/c/97a0095c80634f62.fpc\n"
      "/c/7f7c3eb0b0d5d0fe.mpc\n"
      "/c/c6cbf0427312bb6b.epc\n"
      "/c/976bd79e6f07dd54.fpc\n"
      "/c/faae92c322fbfe20.mpc\n"
      "/c/ca1c6d0554ae1f6b.epc\n"
      "/c/4f45f419d95f01f8.fpc\n"
      "/c/d4529911bc9ebd34.mpc\n"
      "/c/9c58968383b2a270.epc\n"
      "/c/8c5471662ec45bab.fpc\n"
      "/c/88d974be2917f547.mpc\n"
      "/c/99eb7ed2e78df688.epc\n"
      "/c/a55b550833a624f3.fpc\n"
      "/c/7f7c3eb0b0d5d0fe.mpc\n"
      "/c/fbf9930c63ff8866.epc\n"
      "/c/642c0c55190982ad.fpc\n"
      "/c/7f7c3eb0b0d5d0fe.mpc\n"
      "/c/d1852be3a44e7470.epc\n"
      "/c/905438f3883c74d3.fpc\n"
      "/c/7f7c3eb0b0d5d0fe.mpc\n"
      "/c/16a30252ba59e251.epc\n"
      "/c/97a0095c80634f62.fpc\n"
      "/c/7d47c6c7536e908f.mpc\n";
  if (names != expected)
    fprintf(stderr, "names:\n%s", names.c_str());
  test::ExpectTrue("page cache names stay the same", names == expected);
}

// FB2 keeps its notes in a second <body>. It opens a new page, so it must be
// laid out from the first screen even when the story ended on the second one.
// Every link of a page, with its label, in reading order.
struct NoteLink {
  std::vector<uint32_t> label;
  std::string href;
};
std::vector<NoteLink> LinksOf(Book &book) {
  std::vector<NoteLink> out;
  for (int page = 0; page < book.GetPageCount(); ++page) {
    Page *current = book.GetPage(page);
    const u32 *buf = current->GetBuffer();
    for (int i = 0; i < current->GetLength(); ++i) {
      if (buf[i] == TEXT_LINK_START) {
        NoteLink link;
        const std::string *href = book.GetInlineLinkHref((u16)buf[i + 1]);
        link.href = href ? *href : "";
        footnote_utils::ExtractLinkLabel(buf, (size_t)current->GetLength(),
                                         (size_t)i + 2, &link.label);
        out.push_back(link);
      }
      i += text_token_utils::PayloadWords(buf[i]);
    }
  }
  return out;
}

// FB2 keeps its notes in a second body and links to them with "#id".
void TestFb2NoteLinks() {
  const std::string root = getenv("TEST_CBZ_READING_DIR");
  fb2_page_cache::SetCacheDirForTest((root + "/fb2-notes").c_str());
  const int notes = 60;
  std::string story, titled, subtitled;
  char text[256];
  for (int i = 1; i <= notes; ++i) {
    snprintf(text, sizeof(text),
             "<p>Some words of the story<a l:href=\"#N%d\"%s>[%d]</a> go on.</p>",
             i, i % 2 ? " type=\"note\"" : "", i);
    story += text;
    snprintf(text, sizeof(text),
             "<section id=\"N%d\"><title><p>%d</p></title><p>explained%d with "
             "some more words after it</p></section>", i, i, i);
    titled += text;
    snprintf(text, sizeof(text),
             "<subtitle id=\"N%d\">%d</subtitle><p>explained%d with some more "
             "words after it</p>", i, i, i);
    subtitled += text;
  }
  const std::string head =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
      "<FictionBook xmlns:l=\"http://www.w3.org/1999/xlink\"><body><section>" +
      story + "</section></body><body name=\"notes\">";
  const std::string bodies[2] = {
      titled, "<section>" + subtitled + "</section>"};
  for (int kind = 0; kind < 2; ++kind) {
    const std::string name = "note-links-" + std::to_string(kind) + ".fb2";
    std::ofstream((root + "/" + name).c_str(), std::ios::binary)
        << head << bodies[kind] << "</body></FictionBook>";
    for (unsigned char orientation : {0, 2}) {
      for (int pass = 0; pass < 2; ++pass) { // parsed, then from the cache
        DrawnDoc doc(orientation, 12);
        test::ExpectEq("FB2 with notes opens",
                       doc.Run("TEST_CBZ_READING_DIR", name.c_str()), 0);
        const std::vector<NoteLink> links = LinksOf(*doc.book);
        test::ExpectEq("every note has its link", (int)links.size(), notes);
        for (int i = 0; i < notes; ++i) {
          const bool marked = footnote_utils::IsMarkedNoteHref(links[i].href);
          u16 page = 0;
          test::ExpectTrue(
              "the link finds its note",
              doc.book->FindChapterAnchorPage(
                  footnote_utils::StripNoteMarker(links[i].href), &page));
          // As the reader does: the page of the anchor, then the next one.
          const auto tokens = [&](int at) {
            Page *p = doc.book->GetPage(at);
            return std::vector<uint32_t>(p->GetBuffer(),
                                         p->GetBuffer() + p->GetLength());
          };
          const std::vector<uint32_t> here = tokens(page);
          std::vector<uint32_t> note;
          bool cut = false;
          bool ok = footnote_utils::FindNote(here, NULL, links[i].label, marked,
                                             &note, &cut);
          if ((!ok || cut) && page + 1 < doc.book->GetPageCount()) {
            const std::vector<uint32_t> after = tokens(page + 1);
            ok = footnote_utils::FindNote(here, &after, links[i].label, marked,
                                          &note, &cut);
          }
          test::ExpectTrue("the note can be shown", ok);
          const std::string shown(note.begin(), note.end());
          const std::string number = std::to_string(i + 1);
          test::ExpectStrEq("the whole note is shown", shown.c_str(),
                            (number + " explained" + number +
                             " with some more words after it").c_str());
        }
      }
    }
  }
}

// The language decides the hyphenation and with it the name of the page cache,
// so a book the library has not indexed yet must read it before anything else.
void TestFb2LanguageOnFirstOpen() {
  TestHyphenationPatterns patterns;
  const std::string root = getenv("TEST_CBZ_READING_DIR");
  fb2_page_cache::SetCacheDirForTest((root + "/fb2-language").c_str());
  std::string words;
  for (int i = 0; i < 40; ++i)
    words += "extraordinariamente responsabilidades internacionalización ";
  std::ofstream((root + "/language.fb2").c_str(), std::ios::binary)
      << "<?xml version=\"1.0\" encoding=\"utf-8\"?><FictionBook><description>"
         "<title-info><book-title>T</book-title><lang>es</lang></title-info>"
         "</description><body><section><p>Q01 " << words
      << "</p></section></body></FictionBook>";
  LayoutRun run(2, true, 0);
  test::ExpectEq("FB2 with a language opens",
                 run.d.Run("TEST_CBZ_READING_DIR", "language.fb2"), 0);
  test::ExpectStrEq("FB2 language", run.d.book->GetLanguage().c_str(), "es");
  test::ExpectGt("the first opening hyphenates", run.Hyphens("Q01"), 0);

  // MOBI shares the opening; its language is in the header.
  const char *kf8 = getenv("TEST_KF8_DIR");
  test::ExpectTrue("KF8 fixture folder supplied", kf8 != nullptr);
  mobi_page_cache::SetCacheDirForTest((root + "/fb2-language").c_str());
  LayoutRun mobi(2, true, 0);
  test::ExpectEq("MOBI with a language opens",
                 mobi.d.Run("TEST_KF8_DIR", "kf8-book.azw3"), 0);
  test::ExpectStrEq("MOBI language", mobi.d.book->GetLanguage().c_str(), "en");
}

// Inline code keeps the spaces of its source and follows its own way to the
// page: it must still respect the margins of the paragraph around it.
void TestPreWrapKeepsBlockMargins() {
  const std::string root = getenv("TEST_CBZ_READING_DIR");
  fb2_page_cache::SetCacheDirForTest((root + "/pre-margins").c_str());
  const std::string code =
      "<code style=\"white-space:pre-wrap\">alpha beta gamma delta epsilon "
      "zeta eta theta iota kappa lambda omicron</code>";
  std::ofstream((root + "/pre-margins.fb2").c_str(), std::ios::binary)
      << "<?xml version=\"1.0\" encoding=\"utf-8\"?><FictionBook><body><section>"
         "<p style=\"margin-left:20px;margin-right:15px\">Some words before " +
             code + " and quite a few more words after the code.</p>"
         "</section></body></FictionBook>";
  for (unsigned char orientation : {0, 1, 2}) {
    DrawnDoc doc(orientation, 12);
    test::ExpectEq("code in an indented paragraph opens",
                   doc.Run("TEST_CBZ_READING_DIR", "pre-margins.fb2"), 0);
    int lines = 0;
    for (const DrawnDoc::Line &line : doc.lines) {
      if (line.right <= 0)
        continue;
      ++lines;
      test::ExpectEq((line.text + ": left margin").c_str(),
                     line.left - line.margin, 20);
      test::ExpectTrue((line.text + ": right margin").c_str(),
                       line.right <= line.edge - 15);
    }
    test::ExpectGt("the paragraph wraps", lines, 2);
  }
}

void TestSecondFb2BodyStartsOnTheFirstScreen() {
  const std::string root = getenv("TEST_CBZ_READING_DIR");
  fb2_page_cache::SetCacheDirForTest((root + "/fb2-bodies").c_str());
  for (int size : {12, 16}) {
    for (unsigned char orientation : {0, 1, 2}) {
      // Grow the story until it ends on each place of the second screen.
      for (int story = 60; story <= 260; story += 40) {
        const int notes = 900;
        std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                          "<FictionBook><body><section><p>";
        char word[16];
        for (int i = 0; i < story; ++i) {
          snprintf(word, sizeof(word), "s%04d ", i);
          xml += word;
        }
        xml += "</p></section></body><body name=\"notes\"><section><p>";
        for (int i = 0; i < notes; ++i) {
          snprintf(word, sizeof(word), "n%04d ", i);
          xml += word;
        }
        xml += "</p></section></body></FictionBook>";
        const std::string name = "bodies-" + std::to_string(size) + "-" +
                                 std::to_string(orientation) + "-" +
                                 std::to_string(story) + ".fb2";
        FILE *file = fopen((root + "/" + name).c_str(), "wb");
        test::ExpectTrue("FB2 fixture opens for writing", file != nullptr);
        fwrite(xml.data(), 1, xml.size(), file);
        fclose(file);
        DrawnDoc doc(orientation, size);
        test::ExpectEq("two-body FB2 opens",
                       doc.Run("TEST_CBZ_READING_DIR", name.c_str()), 0);
        const std::string drawn = doc.Joined();
        size_t found = 0;
        for (int i = 0; i < notes; ++i) {
          snprintf(word, sizeof(word), "n%04d", i);
          found += drawn.find(word) != std::string::npos;
        }
        test::ExpectEq("every word of the notes is drawn", (int)found, notes);
        // word_screen counts the left buffer first; turned right reads it last.
        if (orientation == 1)
          for (int &screen : doc.word_screen)
            screen ^= 1;
        std::set<int> used(doc.word_screen.begin(), doc.word_screen.end());
        const int last = *used.rbegin();
        int first_note = -1;
        for (size_t i = 0; i < doc.words.size() && first_note < 0; ++i)
          if (doc.words[i][0] == 'n')
            first_note = doc.word_screen[i];
        test::ExpectEq("notes open on a first screen", first_note % 2, 0);
        for (int screen = first_note; screen <= last; ++screen)
          test::ExpectTrue("no screen of the notes is left empty",
                           used.count(screen) == 1);
      }
    }
  }
  fb2_page_cache::SetCacheDirForTest(nullptr);
  puts("PASS: a second FB2 body starts on the first screen");
}

void TestEveryWordIsDrawn() {
  const char *cache = getenv("TEST_CBZ_READING_DIR");
  mobi_page_cache::SetCacheDirForTest((std::string(cache) + "/drawn").c_str());
  for (int size : {10, 12, 16, 20}) {
    for (unsigned char orientation : {0, 1, 2}) {
      DrawnDoc mobi(orientation, size);
      test::ExpectEq("drawn MOBI opens",
                     mobi.Run("TEST_MOBI_READING_DIR", "raw.mobi"), 0);
      const std::string drawn = mobi.Joined();
      size_t found = 0;
      for (int i = 1; i <= 4000; ++i) {
        char word[16];
        snprintf(word, sizeof(word), "TOKEN%04d", i);
        const bool seen = drawn.find(word) != std::string::npos;
        if (!seen)
          fprintf(stderr, "not drawn: %s size=%d orientation=%d\n", word, size,
                  orientation);
        found += seen;
      }
      test::ExpectEq("every MOBI word is drawn", (int)found, 4000);
      DrawnDoc odt(orientation, size);
      test::ExpectEq("drawn ODT opens",
                     odt.Run("TEST_ODT_READING_DIR", "layout.odt"), 0);
      const std::string text = odt.Joined();
      size_t fillers = 0;
      for (size_t at = 0; (at = text.find("extraordinariamente", at)) !=
                          std::string::npos; ++at)
        ++fillers;
      // Q01 to Q07, Q09, Q10 and Q12 repeat it four times each.
      test::ExpectEq("every ODT word is drawn", (int)fillers, 40);
    }
  }
  mobi_page_cache::SetCacheDirForTest(nullptr);
  puts("PASS: every paginated word is drawn");
}

void TestMobiParseCloseCachedReopenAndRecovery() {
  const char *folder = getenv("TEST_MOBI_READING_DIR");
  test::ExpectTrue("MOBI fixture folder supplied", folder != nullptr);
  const std::string cache_dir = std::string(folder) + "/cache";
  mobi_page_cache::SetCacheDirForTest(cache_dir.c_str());
  const char *names[] = {"raw.mobi", "palmdoc.mobi"};
  for (const char *name : names) {
    Text text;
    MobiBufferReporter reporter;
    BookContext ctx;
    ctx.text = &text;
    ctx.status_reporter = &reporter;
    const std::string path = std::string(folder) + "/" + name;
    const std::string source = ReadFileBytes(path);
    PageData pages;
    std::vector<ChapterEntry> chapters;
    {
      Book book(ctx);
      book.SetFolderName(folder);
      book.SetFileName(name);
      test::ExpectEq(name, book_parser::Open(&book), 0);
      ExpectMobiContent(&book);
      pages = CapturePageData(&book);
      chapters = book.GetChapters();
      test::ExpectEq("MOBI cache ready before reading", (int)CacheFiles(cache_dir).size(), 1);
      book.Close();
      test::ExpectEq("MOBI close releases pages", book.GetPageCount(), 0);
      test::ExpectTrue("MOBI close releases chapters", book.GetChapters().empty());
    }
    const std::vector<std::string> caches = CacheFiles(cache_dir);
    test::ExpectEq("Close retains one prepared MOBI cache artifact", (int)caches.size(), 1);
    struct stat original;
    test::ExpectEq("source attributes readable", stat(path.c_str(), &original), 0);
    // Preserve the source identity used by the cache key but make decoding
    // impossible. A successful warm open must therefore come from the cache.
    WriteFileBytes(path, std::string(source.size(), '\0'));
    const utimbuf times = {original.st_atime, original.st_mtime};
    test::ExpectEq("preserve fixture timestamp", utime(path.c_str(), &times), 0);
    Book reopened(ctx);
    reopened.SetFolderName(folder);
    reopened.SetFileName(name);
    test::ExpectEq("cached open succeeds with source decoding unavailable", book_parser::Open(&reopened), 0);
    ExpectMobiContent(&reopened);
    test::ExpectTrue("cache preserves every page codepoint", CapturePageData(&reopened) == pages);
    for (size_t i = 0; i < chapters.size(); ++i)
      test::ExpectEq("cache preserves chapter targets", reopened.GetChapters()[i].page, chapters[i].page);
    reopened.Close();
    test::ExpectEq("remove cache for negative control", remove(caches[0].c_str()), 0);
    test::ExpectTrue("same invalid source fails without the cache", book_parser::Open(&reopened) != 0);
    test::ExpectEq("rejected source creates no pages", reopened.GetPageCount(), 0);
    test::ExpectTrue("failed source writes no cache", CacheFiles(cache_dir).empty());
    reopened.Close();
    WriteFileBytes(path, source);
    test::ExpectEq("restore fixture timestamp", utime(path.c_str(), &times), 0);
    test::ExpectEq("MOBI recovers after invalid source", book_parser::Open(&reopened), 0);
    ExpectMobiContent(&reopened);
    reopened.Close();
    const std::vector<std::string> restored_caches = CacheFiles(cache_dir);
    test::ExpectEq("recovery recreates one cache", (int)restored_caches.size(), 1);
    const std::string saved_cache = ReadFileBytes(restored_caches[0]);
    WriteFileBytes(restored_caches[0], saved_cache.substr(0, saved_cache.size() / 2));
    test::ExpectEq("partial cache falls back to the real MOBI parser", book_parser::Open(&reopened), 0);
    ExpectMobiContent(&reopened);
    test::ExpectTrue("fallback discards partially loaded pages", CapturePageData(&reopened) == pages);
    test::ExpectTrue("partial cache is replaced before reading",
                     ReadFileBytes(restored_caches[0]) == saved_cache);
    reopened.Close();
    test::ExpectTrue("Close keeps the replaced cache", ReadFileBytes(restored_caches[0]) == saved_cache);
    text.pixelsize += 4;
    test::ExpectEq("MOBI opens with a different layout", book_parser::Open(&reopened), 0);
    ExpectMobiContent(&reopened);
    test::ExpectGt("different layout saves before reading",
                   (int)CacheFiles(cache_dir).size(), (int)restored_caches.size());
    test::ExpectGt("larger font actually repaginates", reopened.GetPageCount(), (int)pages.size());
    reopened.Close();
    for (const std::string &cache : CacheFiles(cache_dir))
      test::ExpectEq("remove isolated MOBI cache", remove(cache.c_str()), 0);
    reopened.SetFileName((std::string("truncated-") + name).c_str());
    test::ExpectTrue("truncated MOBI is rejected through dispatch", book_parser::Open(&reopened) != 0);
    reopened.Close();
    test::ExpectTrue("failed MOBI close leaves no cache", CacheFiles(cache_dir).empty());
    printf("PASS: real MOBI %s, %lu pages, 4000 ordered words, four chapters, cache and recovery\n",
           name, (unsigned long)pages.size());
  }
  mobi_page_cache::SetCacheDirForTest(nullptr);
  fb2_page_cache::SetCacheDirForTest(nullptr);
}

void ExpectClosedReadingState(Book *book) {
  test::ExpectEq("Close releases pages after interruption", book->GetPageCount(), 0);
  test::ExpectTrue("Close releases chapters after interruption", book->GetChapters().empty());
  test::ExpectEqU("Close releases links after interruption", book->GetInlineLinkHrefCount(), 0);
  test::ExpectEqU("Close releases anchors after interruption", book->GetChapterAnchorCount(), 0);
  test::ExpectTrue("Close releases document navigation", book->GetChapterDocStartPages().empty());
}

void ExpectCompleteRecoveryEpub(Book *book, bool expect_middle = true) {
  const std::string content = BookText(book);
  test::ExpectStrContains("EPUB includes start of first document", content.c_str(), "FIRST-START");
  test::ExpectStrContains("EPUB includes end of first document", content.c_str(), "FIRST-END");
  test::ExpectStrContains("EPUB reaches final spine document", content.c_str(), "FINAL-SPINE");
  test::ExpectStrEq("EPUB metadata survives recovery", book->GetTitle(), "EPUB Recovery Fixture");
  if (expect_middle) {
    test::ExpectStrContains("EPUB includes the middle document", content.c_str(), "MIDDLE-SPINE");
  }
  test::ExpectEq("EPUB retains complete navigation", (int)book->GetChapters().size(), 3);
  bool first_found = false, last_found = false;
  for (const ChapterEntry &chapter : book->GetChapters()) {
    test::ExpectTrue("recovered EPUB chapter targets a readable page", chapter.page < book->GetPageCount());
    first_found |= chapter.title == "first chapter";
    last_found |= chapter.title == "last chapter";
  }
  test::ExpectTrue("EPUB keeps navigation for the valid documents", first_found && last_found);
  test::ExpectGt("EPUB registers real inline links", book->GetInlineLinkHrefCount(), 0);
  test::ExpectGt("EPUB registers real anchors", (int)book->GetChapterAnchorCount(), 0);
}

struct SpineCancellation : IStatusReporter {
  Book *book = nullptr;
  int mode = 0;
  bool enabled = true;
  bool requested = false;
  mutable bool aborted_on_pages = false;
  void PrintStatus(const char *) override {}
  void PrintStatus(std::string) override {}
  bool ShouldAbortWork() const override {
    if (!enabled)
      return false;
    if (mode == 2 && book && book->GetPageCount() > 0)
      return aborted_on_pages = true;
    return requested;
  }
};

void TestEpubInterruptedSpineAndRecovery() {
  const char *folder = getenv("TEST_EPUB_RECOVERY_DIR");
  test::ExpectTrue("EPUB recovery folder supplied", folder != nullptr);
  const std::string cache_dir = std::string(folder) + "/cache-cancel";
  epub_page_cache::SetCacheDirForTest(cache_dir.c_str());
  for (int mode = 0; mode < 3; ++mode) {
    Text text;
    SpineCancellation cancellation;
    cancellation.mode = mode;
    BookContext ctx;
    ctx.text = &text;
    ctx.status_reporter = &cancellation;
    Book book(ctx);
    cancellation.book = &book;
    book.SetFolderName(folder);
    book.SetFileName("valid.epub");
    book.format = FORMAT_EPUB;
    ReflowPreparation prep;
    test::ExpectTrue("interrupted EPUB preparation begins",
                     prep.Begin(&book, std::string(folder) + "/valid.epub"));
    ReflowPreparation::Result result = ReflowPreparation::Pending;
    bool first_completed = false;
    std::string partial;
    while (result == ReflowPreparation::Pending) {
      // The first document is parsed once its pages start being saved.
      if (!first_completed &&
          std::string(prep.Label()).find("saving") != std::string::npos) {
        first_completed = true;
        partial = BookText(&book);
        if (mode == 0)
          book.RequestAbortOpen();
        else if (mode == 1)
          cancellation.requested = true;
      }
      result = prep.Step();
    }
    test::ExpectTrue("interrupted EPUB returns cancellation",
                     result == ReflowPreparation::Cancelled);
    test::ExpectTrue("cancellation happens at the intended boundary",
                     first_completed == (mode != 2));
    if (mode == 2) {
      test::ExpectTrue("XML streaming aborts after actual content was parsed",
                       cancellation.aborted_on_pages);
    } else {
      test::ExpectStrContains("cancelled book reached the first document", partial.c_str(), "FIRST-START");
      test::ExpectStrContains("cancellation follows the completed document", partial.c_str(), "FIRST-END");
      test::ExpectTrue("cancelled book never reaches the next document", partial.find("MIDDLE-SPINE") == std::string::npos);
      test::ExpectTrue("cancelled book never reaches the last document", partial.find("FINAL-SPINE") == std::string::npos);
    }
    ExpectClosedReadingState(&book);
    book.Close();
    test::ExpectTrue("cancelled EPUB writes no partial cache", CacheFiles(cache_dir).empty());

    cancellation.enabled = false;
    // Reuse the Book through a different parser before returning to this EPUB.
    book.SetFolderName(TEST_FIXTURES_DIR "/books");
    book.SetFileName("basic.txt");
    book.format = FORMAT_UNDEF;
    test::ExpectEq("TXT opens after interrupted EPUB", book_parser::Open(&book), 0);
    const std::string other = BookText(&book);
    test::ExpectStrContains("recovery uses the requested TXT", other.c_str(), "tiny TXT fixture");
    test::ExpectTrue("TXT contains no interrupted EPUB content", other.find("FIRST-START") == std::string::npos);
    book.Close();
    book.SetFolderName(folder);
    book.SetFileName("valid.epub");
    book.format = FORMAT_EPUB;
    test::ExpectEq("same EPUB opens completely after cancellation", book_parser::Open(&book), 0);
    ExpectCompleteRecoveryEpub(&book);
    book.Close();
    ExpectClosedReadingState(&book);
    const std::vector<std::string> caches = CacheFiles(cache_dir);
    test::ExpectEq("complete recovery creates one EPUB cache", (int)caches.size(), 1);
    test::ExpectEq("remove isolated recovery cache", remove(caches[0].c_str()), 0);
    printf("PASS: EPUB cancellation mode %d, partial-cache rejection and cross-format recovery\n", mode);
  }
  epub_page_cache::SetCacheDirForTest(nullptr);
}

void TestEpubXmlRecoveryAndZipFailure() {
  const char *folder = getenv("TEST_EPUB_RECOVERY_DIR");
  test::ExpectTrue("EPUB recovery folder supplied", folder != nullptr);
  const char *variants[] = {"valid", "badxml", "badcrc"};
  for (const char *variant : variants) {
    const std::string cache_dir = std::string(folder) + "/cache-" + variant;
    epub_page_cache::SetCacheDirForTest(cache_dir.c_str());
    Text text;
    CancelReporter reporter;
    BookContext ctx;
    ctx.text = &text;
    ctx.status_reporter = &reporter;
    Book book(ctx);
    book.SetFolderName(folder);
    book.SetFileName((std::string(variant) + ".epub").c_str());
    book.format = FORMAT_EPUB;
    const u8 result = book_parser::Open(&book);
    if (std::string(variant) == "badcrc") {
      test::ExpectEq("ZIP checksum failure rejects the opening", result, (u8)1);
      test::ExpectEq("CRC failure leaves no partial pages", book.GetPageCount(), 0);
      book.Close();
      ExpectClosedReadingState(&book);
      test::ExpectTrue("CRC failure writes no partial cache", CacheFiles(cache_dir).empty());
      book.SetFileName("valid.epub");
      test::ExpectEq("valid EPUB opens after fatal ZIP failure", book_parser::Open(&book), 0);
    } else {
      test::ExpectEq("valid ZIP with recoverable XHTML opens", result, 0);
    }
    ExpectCompleteRecoveryEpub(&book, std::string(variant) != "badxml");
    const text_search::Match before = ExpectSearch(&book, "FIRST-START link label");
    ExpectSearch(&book, "FINAL-SPINE");
    ExpectSearch(&book, "FIRST-END MIDDLE-SPINE", false); // Separate XHTML documents are barriers.
    book.Close();
    test::ExpectEq("reopen EPUB through actual page cache", book_parser::Open(&book), 0);
    const text_search::Match after = ExpectSearch(&book, "FIRST-START link label");
    test::ExpectTrue("cached EPUB retains search coordinates", before.start == after.start && before.end == after.end);
    ExpectSearch(&book, "FINAL-SPINE");
    book.Close();
    ExpectClosedReadingState(&book);
    for (const std::string &cache : CacheFiles(cache_dir))
      test::ExpectEq("remove isolated archive test cache", remove(cache.c_str()), 0);
    printf("PASS: EPUB %s, XML/ZIP error distinction and recovery\n", variant);
  }
  epub_page_cache::SetCacheDirForTest(nullptr);
}

struct AbortAfterFirstPages : IStatusReporter {
  Book *book = nullptr;
  bool enabled = true;
  void PrintStatus(const char *) override {}
  void PrintStatus(std::string) override {}
  bool ShouldAbortWork() const override {
    return enabled && book && book->GetPageCount() > 0;
  }
};

void TestEpubDispatchUsesPreparation() {
  const char *folder = getenv("TEST_EPUB_RECOVERY_DIR");
  test::ExpectTrue("EPUB recovery folder supplied", folder != nullptr);
  const std::string cache_dir = std::string(folder) + "/cache-dispatch";
  epub_page_cache::SetCacheDirForTest(cache_dir.c_str());
  Text text;
  AbortAfterFirstPages reporter;
  BookContext ctx;
  ctx.text = &text;
  ctx.status_reporter = &reporter;
  Book book(ctx);
  reporter.book = &book;
  book.SetFolderName(folder);
  book.SetFileName("valid.epub");
  book.format = FORMAT_EPUB;
  test::ExpectEq("cancelled preparation reports it", book_parser::Open(&book), BOOK_ERR_CANCELLED);
  test::ExpectEq("cancelled preparation keeps no pages", book.GetPageCount(), 0);
  test::ExpectTrue("cancelled preparation keeps no cache", CacheFiles(cache_dir).empty());

  reporter.enabled = false;
  test::ExpectEq("EPUB opens through the preparation", book_parser::Open(&book), 0);
  ExpectCompleteRecoveryEpub(&book);
  test::ExpectEq("the preparation saved the cache", (int)CacheFiles(cache_dir).size(), 1);
  book.Close();
  for (const std::string &cache : CacheFiles(cache_dir))
    remove(cache.c_str());
  epub_page_cache::SetCacheDirForTest(nullptr);
}

void TestWarmEpubTocRepair() {
  const char *folder = getenv("TEST_EPUB_RECOVERY_DIR");
  test::ExpectTrue("TOC repair fixture folder supplied", folder != nullptr);
  const std::string cache_dir = std::string(folder) + "/cache-toc-repair";
  test::ExpectEq("create isolated TOC cache", mkdir(cache_dir.c_str(), 0700), 0);
  epub_page_cache::SetCacheDirForTest(cache_dir.c_str());
  Text text;
  BookContext ctx; ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(folder); book.SetFileName("valid.epub"); book.format = FORMAT_EPUB;
  test::ExpectEq("open real TOC fixture", book_parser::Open(&book), 0);
  test::ExpectGt("source fixture has chapters", (int)book.GetChapters().size(), 0);
  std::vector<std::string> caches = CacheFiles(cache_dir);
  test::ExpectEq("one cache prepared", (int)caches.size(), 1);
  // Publish the same pages again without the chapter table.
  book.ClearChapters();
  reflow_block_cache::Writer writer;
  test::ExpectTrue("begin chapterless cache", writer.Begin(&book, caches[0]) &&
                   writer.AppendDocument(0, book.GetPageCount()));
  while (writer.Step() == reflow_block_cache::Pending) {}
  test::ExpectTrue("finish chapterless cache", writer.Finish());
  while (writer.Step() == reflow_block_cache::Pending) {}
  test::ExpectTrue("chapterless cache published",
                   writer.GetResult() == reflow_block_cache::Complete);
  writer.Abort();
  book.Close();
  test::ExpectEq("open cached pages and repair TOC", book_parser::Open(&book), 0);
  test::ExpectGt("TOC is repaired before reading", (int)book.GetChapters().size(), 0);
  book.Close();
  for (const std::string &cache : CacheFiles(cache_dir))
    remove(cache.c_str());
  rmdir(cache_dir.c_str());
  epub_page_cache::SetCacheDirForTest(nullptr);
}

void TestUtf8DetectionAndPassThrough() {
  const std::string utf8 = "\xC2\xA1Hola, se\xC3\xB1or!";

  bool used_utf8_guess = false;
  bool used_legacy_guess = false;
  const std::string detected =
      mobi_text_decode::DecodeBytesToUtf8(utf8, 0, &used_utf8_guess,
                                          &used_legacy_guess);
  test::ExpectStrEq("unknown encoding utf8 passthrough", detected.c_str(),
                    utf8.c_str());
  test::ExpectTrue("unknown encoding used_utf8_guess", used_utf8_guess);
  test::ExpectFalse("unknown encoding used_legacy_guess", used_legacy_guess);

  used_utf8_guess = true;
  used_legacy_guess = true;
  const std::string explicit_utf8 =
      mobi_text_decode::DecodeBytesToUtf8(utf8, 65001, &used_utf8_guess,
                                          &used_legacy_guess);
  test::ExpectStrEq("explicit utf8 passthrough", explicit_utf8.c_str(),
                    utf8.c_str());
  test::ExpectFalse("explicit utf8 used_utf8_guess", used_utf8_guess);
  test::ExpectFalse("explicit utf8 used_legacy_guess", used_legacy_guess);
}

void TestDecodeIso88591() {
  const std::string raw = std::string("Ol") + "\xE1" + " mundo";
  bool used_utf8_guess = true;
  bool used_legacy_guess = true;
  const std::string decoded =
      mobi_text_decode::DecodeBytesToUtf8(raw, 28591, &used_utf8_guess,
                                          &used_legacy_guess);

  test::ExpectStrEq("iso-8859-1 decode", decoded.c_str(), "Ol\xC3\xA1 mundo");
  test::ExpectFalse("iso-8859-1 used_utf8_guess", used_utf8_guess);
  test::ExpectFalse("iso-8859-1 used_legacy_guess", used_legacy_guess);
}

void TestApplyEmbeddedTitleFromMetadata() {
  mobi_parser_core::MobiHeaderInfo header;
  header.encoding = 1252;
  header.mobi_full_name_off = 12;
  const std::string raw_title = std::string("  T") + "\xED" + "tulo   de   prueba  ";
  header.mobi_full_name_len = static_cast<u32>(raw_title.size());

  std::string rec0(80, '\0');
  rec0.replace(header.mobi_full_name_off, raw_title.size(), raw_title);

  std::string raw = rec0;
  raw.append("NEXT_RECORD");

  header.offsets.push_back(0);
  header.offsets.push_back(static_cast<u32>(rec0.size()));
  header.offsets.push_back(static_cast<u32>(raw.size()));

  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  mobi_text_decode::ApplyEmbeddedTitle(&book, raw, header);
  test::ExpectStrEq("embedded title extracted and normalized", book.GetTitle(),
                    "T\xC3\xADtulo de prueba");
}

void TestUnknownEncodingWithMalformedBytes() {
  const std::string malformed = std::string("A") + "\xFF\x80";
  bool used_utf8_guess = false;
  bool used_legacy_guess = false;

  const std::string decoded =
      mobi_text_decode::DecodeBytesToUtf8(malformed, 0xFFFFFFFFu,
                                          &used_utf8_guess,
                                          &used_legacy_guess);

  test::ExpectTrue("malformed unknown picks legacy guess", used_legacy_guess);
  test::ExpectFalse("malformed unknown utf8 guess", used_utf8_guess);
  test::ExpectStrContains("malformed unknown keeps ascii", decoded.c_str(), "A");
  test::ExpectStrContains("malformed unknown maps cp1252 euro", decoded.c_str(),
                          "\xE2\x82\xAC");
}

void TestNullAndEmptyInputHandling() {
  bool used_utf8_guess = true;
  bool used_legacy_guess = true;
  const std::string decoded =
      mobi_text_decode::DecodeBytesToUtf8("", 1252, &used_utf8_guess,
                                          &used_legacy_guess);
  test::ExpectStrEq("empty decode", decoded.c_str(), "");
  test::ExpectFalse("empty decode utf8 guess", used_utf8_guess);
  test::ExpectFalse("empty decode legacy guess", used_legacy_guess);

  mobi_parser_core::MobiHeaderInfo header;
  header.mobi_full_name_len = 10;
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetTitle("unchanged");
  mobi_text_decode::ApplyEmbeddedTitle(nullptr, "", header);
  mobi_text_decode::ApplyEmbeddedTitle(&book, "", header);
  test::ExpectStrEq("null/empty title apply leaves title unchanged",
                    book.GetTitle(), "unchanged");
}

} // namespace

static void TestInlineZipLifetime() {
  BookContext context;
  Book book(context);
  const char *folder = std::getenv("TEST_IMAGE_VIEWER_DIR");
  book.SetFolderName(folder); book.SetFileName("images.epub");
  const u16 image = book.RegisterInlineImage("OEBPS/tiny.png");
  inline_zip_opens = inline_zip_closes = 0;
  InlineImageMetadata metadata{};
  test::ExpectTrue("probe real zipped image", book.GetInlineImageMetadata(image, &metadata));
  image_memory::Bytes bytes;
  test::ExpectTrue("read image after metadata", book.ReadInlineImageSource(image, &bytes));
  test::ExpectEq("probe and decode share one archive", inline_zip_opens, 1u);
  test::ExpectEq("archive stays owned by book", inline_zip_closes, 0u);
  const u16 missing = book.RegisterInlineImage("OEBPS/not-found.png");
  test::ExpectFalse("missing entry fails safely", book.ReadInlineImageSource(missing, &bytes));
  test::ExpectTrue("archive recovers after missing entry", book.ReadInlineImageSource(image, &bytes));
  book.Close();
  test::ExpectEq("book close releases archive once", inline_zip_closes, 1u);
  book.Close();
  test::ExpectEq("repeated close is safe", inline_zip_closes, 1u);
  const std::string archive = std::string(folder) + "/images.epub";
  unzFile borrowed = unzOpen(archive.c_str());
  test::ExpectTrue("open borrowed probe archive", borrowed != NULL);
  Book parsing(context);
  parsing.SetFolderName(folder); parsing.SetFileName("images.epub");
  parsing.SetInlineImageProbeZip(borrowed);
  const u16 probe_image = parsing.RegisterInlineImage("OEBPS/tiny.png");
  test::ExpectTrue("borrowed metadata probe works", parsing.GetInlineImageMetadata(probe_image, &metadata));
  test::ExpectTrue("borrowed image read works", parsing.ReadInlineImageSource(probe_image, &bytes));
  parsing.Close();
  test::ExpectEq("borrowed archive never closed by book", inline_zip_closes, 1u);
  test::ExpectTrue("borrowed owner can still locate entries", unzLocateFile(borrowed, "OEBPS/tiny.png", 0) == UNZ_OK);
  unzClose(borrowed);
}

static void TestSharedReflowPreparation() {
  const char *folder=getenv("TEST_IMAGE_VIEWER_DIR");
  const std::string directory=std::string(folder)+"/shared-preparation";
  mkdir(directory.c_str(),0700);
  mobi_page_cache::SetCacheDirForTest(directory.c_str());
  fb2_page_cache::SetCacheDirForTest(directory.c_str());
  for(const char *name : {"images.mobi","images.fb2"}) {
    Text text;text.display.width=240;
    BookContext ctx;ctx.text=&text;
    Book book(ctx);book.SetFolderName(folder);book.SetFileName(name);book.SetOpenSessionId(123);
    const std::string source=std::string(folder)+"/"+name;
    ReflowPreparation prep;
    test::ExpectTrue("begin common preparation",prep.Begin(&book,source,512*1024));
    prep.SignalPause();
    test::ExpectTrue("paused preparation does not parse",prep.Step()==ReflowPreparation::Paused && !book.GetPageCount());
    prep.SignalResume();
    unsigned steps=0, last_progress=0, last_total=0;
    std::string stage;
    ReflowPreparation::Result outcome;
    do {
      const std::string next=prep.Label();
      if(next!=stage) {
        stage=next;last_progress=last_total=0;
        const unsigned before=book.GetPageCount();
        prep.SignalPause();test::ExpectTrue("each stage pauses without progress",prep.Step()==ReflowPreparation::Paused && book.GetPageCount()==before);
        prep.SignalResume();
      }
      const unsigned total=prep.Total(), progress=prep.Progress();
      if(total && total==last_total) test::ExpectTrue("stage percentage is monotonic",progress>=last_progress);
      last_total=total;last_progress=progress;
      outcome=prep.Step();
      test::ExpectTrue("preparation makes bounded progress",++steps<10000);
    } while(outcome==ReflowPreparation::Pending);
    test::ExpectTrue("cold shared preparation completes",prep.GetResult()==ReflowPreparation::Complete && !prep.PersistenceFailed());
    test::ExpectTrue("new formats adopt resident backend",book.HasReflowPageCache());
    test::ExpectEqU("cache fallback retains open session",book.GetOpenSessionId(),123);
    PageData expected;
    for(unsigned i=0;i<book.GetPageCount();++i) {
      book.RequestReflowPage(i);
      while(!book.IsReflowPageReady(i)) test::ExpectTrue("page request completes",book.AdvanceReflowPageCache()>=0);
      Page *p=book.GetPage(i);
      expected.emplace_back(p->GetBuffer(),p->GetBuffer()+p->GetLength());
    }
    std::vector<std::string> resources;
    for(unsigned i=0;i<book.GetInlineImageCount();++i) {
      image_memory::Bytes bytes;
      test::ExpectTrue("cold cached source image reads",book.ReadInlineImageSource(i,&bytes));
      resources.emplace_back((const char *)bytes.data(),bytes.size());
    }
    test::ExpectTrue("fixture has original resources",resources.size()>=3);
    if(std::string(name)=="images.fb2") {
      const auto deps=BuildBookParseDeps(&book);const auto &l=deps.layout;
      const auto params=page_cache_utils::BuildLayoutParams(source.c_str(),l.pixel_size,l.linespacing,
          deps.paragraph_spacing,deps.paragraph_indent,deps.orientation,l.margin_left,l.margin_right,l.margin_top,l.margin_bottom,l.regular_font_path.c_str());
      const std::string initial=fb2_page_cache::CachePath(&book,source.c_str(),params);
      book.SetStylePublisherTextIndentOverride(0);
      test::ExpectTrue("FB2 indent policy has a separate persistent cache key",fb2_page_cache::CachePath(&book,source.c_str(),params)!=initial);
      book.SetStylePublisherTextIndentOverride(-1);book.SetStylePublisherBlockMarginsOverride(0);
      test::ExpectTrue("FB2 vertical-margin policy has a separate persistent cache key",fb2_page_cache::CachePath(&book,source.c_str(),params)!=initial);
      book.SetStylePublisherBlockMarginsOverride(-1);book.SetStylePublisherHorizontalMarginsOverride(0);
      test::ExpectTrue("FB2 horizontal-margin policy has a separate persistent cache key",fb2_page_cache::CachePath(&book,source.c_str(),params)!=initial);
      book.SetStylePublisherHorizontalMarginsOverride(-1);book.SetStyleTextAlignOverride(2);
      test::ExpectTrue("FB2 text alignment mode has a separate persistent cache key",fb2_page_cache::CachePath(&book,source.c_str(),params)!=initial);
      book.SetStyleTextAlignOverride(-1);
      Book reference(ctx);reference.SetFolderName(folder);reference.SetFileName(name);
      reference.PrepareForOpen();reference.CaptureEbookImageSetting();
      test::ExpectEq("one-shot XML parser remains a reference",
          xml_book_parser::ParseXmlBookFile(&reference,source.c_str(),true,
              BuildBookParseDeps(&reference)),0);
      test::ExpectTrue("8K XML feeds preserve legacy page tokens",CapturePageData(&reference)==expected);
      test::ExpectEq("8K XML feeds preserve legacy chapter count",reference.GetChapters().size(),book.GetChapters().size());
      for(unsigned i=0;i<reference.GetChapters().size();++i) {
        test::ExpectEq("XML feed boundaries preserve chapter targets",reference.GetChapters()[i].page,book.GetChapters()[i].page);
        test::ExpectTrue("XML feed boundaries preserve chapter labels",reference.GetChapters()[i].title==book.GetChapters()[i].title);
      }
    }

    book.Close();
    // Cancel a fresh layout after it has produced pages; the original cache survives.
    std::map<std::string,std::string> previous;
    for(const auto &f:CacheFiles(directory)) previous[f]=ReadFileBytes(f);
    const int old_size=text.pixelsize;text.SetPixelSize(old_size+1);
    test::ExpectTrue("begin cancellable new layout",prep.Begin(&book,source,512*1024));
    unsigned attempts=0;
    while(!book.GetPageCount() && prep.GetResult()==ReflowPreparation::Pending && ++attempts<10000) prep.Step();
    test::ExpectTrue("cancel after real partial pagination",book.GetPageCount()>0 && prep.GetResult()==ReflowPreparation::Pending);
    prep.Cancel();test::ExpectEq("cancel discards incomplete pages",book.GetPageCount(),0);
    test::ExpectEq("cancel removes its temporary",CacheFiles(directory).size(),previous.size());
    for(const auto &f:previous) test::ExpectTrue("cancel keeps valid previous cache",ReadFileBytes(f.first)==f.second);
    text.SetPixelSize(old_size);
    const std::string original=ReadFileBytes(source);
    struct stat info;stat(source.c_str(),&info);const utimbuf times={info.st_atime,info.st_mtime};
    WriteFileBytes(source,std::string(original.size(),'\0'));utime(source.c_str(),&times);
    book.SetOpenSessionId(456);
    test::ExpectTrue("begin warm preparation with unavailable parser",prep.Begin(&book,source,512*1024));
    while(prep.Step()==ReflowPreparation::Pending) {}
    test::ExpectTrue("warm cache is self sufficient",prep.GetResult()==ReflowPreparation::Complete && book.HasReflowPageCache());
    test::ExpectEq("warm page count",book.GetPageCount(),expected.size());
    for(unsigned i=0;i<book.GetPageCount();++i) {
      book.RequestReflowPage(i);
      while(!book.IsReflowPageReady(i)) test::ExpectTrue("warm page becomes ready",book.AdvanceReflowPageCache()>=0);
      Page *p=book.GetPage(i);
      test::ExpectTrue("warm tokens identical",std::vector<u32>(p->GetBuffer(),p->GetBuffer()+p->GetLength())==expected[i]);
    }
    if(std::string(name)=="images.fb2") {
      for(unsigned i=0;i<resources.size();++i) {
        image_memory::Bytes bytes;
        test::ExpectTrue("FB2 warm resources need no XML",book.ReadInlineImageSource(i,&bytes));
        test::ExpectTrue("FB2 original image bytes identical",std::string((const char *)bytes.data(),bytes.size())==resources[i]);
      }
    }
    if(std::string(name)=="images.fb2") {
      std::string file;
      for(const auto &candidate:CacheFiles(directory)) if(candidate.size()>4 && candidate.substr(candidate.size()-4)==".fpc") file=candidate;
      const std::string saved=ReadFileBytes(file);
      const size_t at=saved.find(resources[0]);
      test::ExpectTrue("resource payload is stored once without conversion",at!=std::string::npos);
      std::string damaged=saved;damaged[at]^=1;WriteFileBytes(file,damaged);
      image_memory::Bytes bytes;
      const auto before=book.GetReflowPageCacheResult();
      test::ExpectFalse("resource CRC rejects damaged image",book.ReadInlineImageSource(0,&bytes));
      test::ExpectTrue("resource failure preserves page reader state",book.GetReflowPageCacheResult()==before);
      WriteFileBytes(file,saved);
    }
    book.Close();WriteFileBytes(source,original);utime(source.c_str(),&times);
  }
  {
    Text text;BookContext ctx;ctx.text=&text;Book book(ctx);
    book.SetFolderName(folder);book.SetFileName("images.fb2");book.AppendPage();
    ReflowPreparation prep;
    test::ExpectFalse("preparation rejects an already populated book",prep.Begin(&book,std::string(folder)+"/images.fb2"));
    test::ExpectTrue("invalid Begin reports failure instead of loading",prep.GetResult()==ReflowPreparation::Failed);
    prep.Cancel();
  }
  {
    Text text;BookContext ctx;ctx.text=&text;Book book(ctx);
    book.SetFolderName(folder);book.SetFileName("missing-source.mobi");
    ReflowPreparation prep;
    test::ExpectFalse("missing source fails initial preparation",prep.Begin(&book,std::string(folder)+"/missing-source.mobi"));
    test::ExpectTrue("missing source reports IO explicitly",prep.GetResult()==ReflowPreparation::IoError);
    prep.Cancel();test::ExpectTrue("cancel clears a latched source error",prep.GetResult()==ReflowPreparation::Cancelled);
  }
  for(const auto &file:CacheFiles(directory)) remove(file.c_str());
  rmdir(directory.c_str());
  mobi_page_cache::SetCacheDirForTest(nullptr);fb2_page_cache::SetCacheDirForTest(nullptr);
}

static void TestMobiLookaheadEnd() {
  Text text;BookContext ctx;ctx.text=&text;
  Book book(ctx);const char *folder=getenv("TEST_MOBI_READING_DIR");
  book.SetFolderName(folder);book.SetFileName("lookahead.mobi");
  const std::string cache=std::string(folder)+"/cache-lookahead";
  mkdir(cache.c_str(),0700);mobi_page_cache::SetCacheDirForTest(cache.c_str());
  ReflowPreparation prep;test::ExpectTrue("begin EOF-lookahead MOBI",prep.Begin(&book,std::string(folder)+"/lookahead.mobi"));
  unsigned steps=0;while(prep.Step()==ReflowPreparation::Pending) test::ExpectTrue("EOF pagination terminates",++steps<10000);
  test::ExpectTrue("long penultimate line is real progress",prep.GetResult()==ReflowPreparation::Complete);
  test::ExpectGt("lookahead fixture exceeds one page batch",book.GetPageCount(),8);
  test::ExpectStrContains("final line survives yielding at EOF",BookText(&book).c_str(),"FINALLOOKAHEAD");
  book.Close();
  for(const auto &file:CacheFiles(cache)) remove(file.c_str());rmdir(cache.c_str());
  mobi_page_cache::SetCacheDirForTest(nullptr);
}


// Every MOBI fixture opened through the Safe and the Stream tier must give the
// same pages, chapters and title, with the wrap fix off and on.
struct StreamOutcome {
  int result = -1;
  PageData pages;
  std::vector<ChapterEntry> chapters;
  std::string title;
};

StreamOutcome OpenMobiTier(const std::string &path, bool stream, bool wrap,
                           const std::string &scratch, unsigned stop_after = 0,
                           bool *scratch_seen = nullptr,
                           int column_width = 0) {
  StreamOutcome out;
  Text text;
  if (column_width)
    text.display.width = column_width;
  CancelReporter reporter;
  BookContext ctx;
  ctx.text = &text;
  ctx.status_reporter = &reporter;
  Book book(ctx);
  const size_t slash = path.find_last_of('/');
  book.SetFolderName(path.substr(0, slash).c_str());
  book.SetFileName(path.substr(slash + 1).c_str());
  book.SetMobiLineWrapFix(wrap);
  book.PrepareForOpen();
  book.CaptureEbookImageSetting();
  mobi_parser::Preparation prep;
  reflow_open_profile::Profile profile = stream
                                             ? reflow_open_profile::StreamProfile()
                                             : reflow_open_profile::SafeProfile();
  if (!prep.Begin(&book, path))
    return out;
  prep.SetProfile(&profile);
  prep.SetScratchBase(scratch);
  ReflowPreparation::Result r;
  unsigned steps = 0;
  do {
    r = prep.Step();
    ++steps;
    if (scratch_seen && access((scratch + ".stream.txt").c_str(), F_OK) == 0)
      *scratch_seen = true;
    if (stop_after && steps == stop_after)
      return out; // cancelled: the preparation is destroyed on return
  } while (r == ReflowPreparation::Pending && steps < 5000000);
  out.result = r == ReflowPreparation::Complete ? 0 : (int)r + 1;
  if (r == ReflowPreparation::Complete) {
    out.pages = CapturePageData(&book);
    out.chapters = book.GetChapters();
    out.title = book.GetTitle();
  }
  return out;
}

void CheckStreamIdentity(const std::string &path) {
  const std::string name = path.substr(path.find_last_of('/') + 1);
  const std::string scratch = path + ".scratch";
  for (int wrap = 0; wrap < 2; ++wrap) {
    const std::string label = name + (wrap ? " wrap" : " plain");
    bool seen = false;
    const StreamOutcome safe = OpenMobiTier(path, false, wrap != 0, scratch);
    const StreamOutcome stream =
        OpenMobiTier(path, true, wrap != 0, scratch, 0, &seen);
    test::ExpectEq((label + ": safe result").c_str(), safe.result, 0);
    test::ExpectEq((label + ": stream result").c_str(), stream.result, 0);
    test::ExpectTrue((label + ": the stream tier wrote its text file").c_str(), seen);
    test::ExpectEq((label + ": page count").c_str(), (int)stream.pages.size(),
                   (int)safe.pages.size());
    test::ExpectTrue((label + ": every page codepoint").c_str(), stream.pages == safe.pages);
    test::ExpectStrEq((label + ": title").c_str(), stream.title.c_str(), safe.title.c_str());
    test::ExpectEq((label + ": chapter count").c_str(), (int)stream.chapters.size(),
                   (int)safe.chapters.size());
    for (size_t i = 0; i < safe.chapters.size() && i < stream.chapters.size(); ++i) {
      test::ExpectEq((label + ": chapter page").c_str(), stream.chapters[i].page, safe.chapters[i].page);
      test::ExpectStrEq((label + ": chapter title").c_str(), stream.chapters[i].title.c_str(),
                        safe.chapters[i].title.c_str());
      test::ExpectEq((label + ": chapter level").c_str(), stream.chapters[i].level, safe.chapters[i].level);
    }
    test::ExpectTrue((label + ": temporary files removed").c_str(),
                     access((scratch + ".stream.txt").c_str(), F_OK) != 0 &&
                         access((scratch + ".stream2.txt").c_str(), F_OK) != 0);
    printf("PASS: stream == safe for %s (%d pages, %d chapters)\n", label.c_str(),
           (int)safe.pages.size(), (int)safe.chapters.size());
  }
}

void TestMobiStreamIdentity() {
  std::vector<std::string> paths;
  for (const char *env : {"TEST_MOBI_STREAM_DIR", "TEST_MOBI_READING_DIR",
                          "TEST_IMAGE_VIEWER_DIR", "TEST_MOBI_EXTRA_DIR"}) {
    const char *dir = getenv(env);
    if (!dir)
      continue;
    DIR *d = opendir(dir);
    if (!d)
      continue;
    while (dirent *e = readdir(d)) {
      const std::string name = e->d_name;
      if (name.size() > 5 && name.substr(name.size() - 5) == ".mobi" &&
          name.compare(0, 10, "truncated-") != 0)
        paths.push_back(std::string(dir) + "/" + name);
    }
    closedir(d);
  }
  test::ExpectTrue("MOBI fixtures for the tier comparison", paths.size() >= 12);
  std::sort(paths.begin(), paths.end());
  for (const std::string &path : paths)
    CheckStreamIdentity(path);

  // Cancelling inside the conversion pass leaves no temporary file behind.
  const char *dir = getenv("TEST_MOBI_STREAM_DIR");
  const std::string path = std::string(dir) + "/large-palmdoc.mobi";
  const std::string scratch = path + ".cancel";
  bool seen = false;
  OpenMobiTier(path, true, true, scratch, 40, &seen);
  test::ExpectTrue("the cancelled open had started its text file", seen);
  test::ExpectTrue("cancel removes the temporary text",
                   access((scratch + ".stream.txt").c_str(), F_OK) != 0 &&
                       access((scratch + ".stream2.txt").c_str(), F_OK) != 0);
  // A stale temporary file from an interrupted run is replaced.
  WriteFileBytes(scratch + ".stream.txt", "stale");
  WriteFileBytes(scratch + ".stream2.txt", "stale");
  const StreamOutcome safe = OpenMobiTier(path, false, true, scratch);
  const StreamOutcome again = OpenMobiTier(path, true, true, scratch);
  test::ExpectTrue("stale temporary text does not leak into the pages", again.pages == safe.pages);
  test::ExpectTrue("stale temporary files are gone",
                   access((scratch + ".stream.txt").c_str(), F_OK) != 0 &&
                       access((scratch + ".stream2.txt").c_str(), F_OK) != 0);
}

// A failed save after the Stream tier released pages must not complete (the
// pages are gone); the same failure without a release still completes.
struct PersistenceOutcome {
  ReflowPreparation::Result result;
  bool persistence_failed;
  unsigned empty_pages; // pages without a buffer when the save is checked
  std::string label;
};

PersistenceOutcome RunCorruptedValidate(const std::string &path,
                                        const std::string &cache_dir) {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  const size_t slash = path.find_last_of('/');
  book.SetFolderName(path.substr(0, slash).c_str());
  book.SetFileName(path.substr(slash + 1).c_str());
  ReflowPreparation prep;
  PersistenceOutcome out = {ReflowPreparation::Pending, false, 0, ""};
  test::ExpectTrue("begin preparation", prep.Begin(&book, path, 512 * 1024));
  bool sabotaged = false;
  unsigned steps = 0;
  bool counted = false;
  do {
    if (!counted && std::string(prep.Label()) == "finalizing cache... B: cancel") {
      // Before the cache reader touches any page.
      for (int p = 1; p + 8 < book.GetPageCount(); ++p)
        out.empty_pages += book.GetPage(p)->GetLength() == 0;
      counted = true;
    }
    if (!sabotaged && std::string(prep.Label()) == "checking cache... B: cancel") {
      const std::vector<std::string> caches = CacheFiles(cache_dir);
      test::ExpectEq("one cache to corrupt", (int)caches.size(), 1);
      const std::string good = ReadFileBytes(caches[0]);
      WriteFileBytes(caches[0], std::string(good.size(), '\x5a'));
      sabotaged = true;
    }
    out.result = prep.Step();
    test::ExpectTrue("bounded progress", ++steps < 5000000);
  } while (out.result == ReflowPreparation::Pending);
  test::ExpectTrue("validation was reached", sabotaged);
  out.persistence_failed = prep.PersistenceFailed();
  out.label = prep.Label();
  return out;
}

void TestStreamPersistenceFailure() {
  const char *dir = getenv("TEST_MOBI_STREAM_DIR");
  test::ExpectTrue("stream fixtures", dir != nullptr);
  const std::string path = std::string(dir) + "/large-palmdoc.mobi";
  const std::string cache_dir = std::string(dir) + "/persist-cache";
  mkdir(cache_dir.c_str(), 0700);
  mobi_page_cache::SetCacheDirForTest(cache_dir.c_str());
  // The debug seams read these files relative to the working directory.
  mkdir("sdmc:", 0700);
  mkdir("sdmc:/3ds", 0700);
  mkdir("sdmc:/3ds/3dslibris", 0700);
  const std::string stream_flag = "sdmc:/3ds/3dslibris/reflow_stream.flag";
  const std::string safe_flag = "sdmc:/3ds/3dslibris/reflow_safe.flag";
  WriteFileBytes(stream_flag, "1");
  const PersistenceOutcome stream = RunCorruptedValidate(path, cache_dir);
  remove(stream_flag.c_str());
  test::ExpectTrue("most pages were released before the failure", stream.empty_pages > 300);
  test::ExpectTrue("a released book does not complete",
                   stream.result == ReflowPreparation::IoError);
  test::ExpectStrEq("released failure has its own label", stream.label.c_str(),
                    "cannot save cache for this book");
  test::ExpectTrue("no read prompt after release",
                   stream.label.find("A: read") == std::string::npos);
  for (const std::string &cache : CacheFiles(cache_dir))
    remove(cache.c_str());
  DIR *d = opendir(cache_dir.c_str());
  while (dirent *e = readdir(d))
    test::ExpectTrue("temporary text removed",
                     std::string(e->d_name).find(".stream") == std::string::npos);
  closedir(d);
  // Control: the Safe tier keeps the pages, so it still completes unsaved.
  WriteFileBytes(safe_flag, "1");
  const PersistenceOutcome safe = RunCorruptedValidate(path, cache_dir);
  remove(safe_flag.c_str());
  test::ExpectTrue("safe keeps its pages", safe.empty_pages < 30);
  test::ExpectTrue("safe still completes", safe.result == ReflowPreparation::Complete);
  test::ExpectTrue("safe reports the failed save", safe.persistence_failed);
  test::ExpectStrEq("safe keeps the read prompt", safe.label.c_str(),
                    "cache unavailable; A: read / B: back");
  mobi_page_cache::SetCacheDirForTest(nullptr);
  printf("PASS: stream persistence failure after release is not Complete; safe unchanged\n");
}


// KF8/AZW3: calibre-made fixtures (tests/fixtures/kf8, see its generator).
struct Kf8Outcome {
  int result = -1;
  std::string text;
  std::vector<ChapterEntry> chapters;
  u32 images = 0;
  int image_width = 0, image_height = 0;
  int pages = 0;
  int marker_page = -1; // first page holding CHAPTER3START
  std::string title;
};

Kf8Outcome OpenKf8(const std::string &dir, const char *name, int pixel_size = 0) {
  Kf8Outcome out;
  Text text;
  if (pixel_size)
    text.SetPixelSize((u8)pixel_size);
  MobiBufferReporter reporter;
  BookContext ctx;
  ctx.text = &text;
  ctx.status_reporter = &reporter;
  Book book(ctx);
  book.SetFolderName(dir.c_str());
  book.SetFileName(name);
  out.result = book_parser::Open(&book);
  if (out.result == 0) {
    out.text = BookText(&book);
    out.chapters = book.GetChapters();
    out.images = book.GetInlineImageCount();
    InlineImageMetadata meta = {0, 0, false};
    if (out.images && book.GetInlineImageMetadata(0, &meta) && meta.ok) {
      out.image_width = meta.width;
      out.image_height = meta.height;
    }
    out.pages = book.GetPageCount();
    out.title = book.GetTitle();
    for (int p = 0; p < out.pages && out.marker_page < 0; ++p) {
      const std::vector<std::string> lines =
          page_text_extract_utils::ExtractTextLinesFromPage(book.GetPage(p));
      for (size_t i = 0; i < lines.size(); ++i)
        if (lines[i].find("CHAPTER3START") != std::string::npos)
          out.marker_page = p;
    }
  }
  book.Close();
  return out;
}

// Whitespace-separated words, with the list bullets that only the KF8 markup
// has ("- ") dropped, so MOBI7 and KF8 text can be compared word for word.
std::vector<std::string> Kf8Words(const std::string &text) {
  std::vector<std::string> words;
  std::string word;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i < text.size() && !isspace((unsigned char)text[i])) {
      word.push_back(text[i]);
      continue;
    }
    if (!word.empty() && word != "-")
      words.push_back(word);
    word.clear();
  }
  return words;
}

unsigned Kf8BE32(const std::string &d, size_t at) {
  return ((unsigned char)d[at] << 24) | ((unsigned char)d[at + 1] << 16) |
         ((unsigned char)d[at + 2] << 8) | (unsigned char)d[at + 3];
}
void Kf8PutBE32(std::string *d, size_t at, unsigned v) {
  for (int i = 0; i < 4; ++i)
    (*d)[at + i] = (char)(v >> (24 - 8 * i));
}

void TestKf8Reading() {
  const char *folder = getenv("TEST_KF8_DIR");
  test::ExpectTrue("KF8 fixture folder supplied", folder != nullptr);
  const std::string dir = folder;
  const std::string cache_dir = dir + "/cache";
  mkdir(cache_dir.c_str(), 0777);
  mobi_page_cache::SetCacheDirForTest(cache_dir.c_str());

  const Kf8Outcome azw3 = OpenKf8(dir, "kf8-book.azw3");
  const Kf8Outcome plain = OpenKf8(dir, "kf8-book-uncompressed.azw3");
  const Kf8Outcome old7 = OpenKf8(dir, "kf8-book-old.mobi");
  const Kf8Outcome both = OpenKf8(dir, "kf8-book-both.mobi");
  test::ExpectEq("KF8-only .azw3 opens", azw3.result, 0);
  test::ExpectEq("uncompressed KF8 opens", plain.result, 0);
  test::ExpectEq("MOBI7 reference opens", old7.result, 0);
  test::ExpectEq("combo MOBI7+KF8 opens", both.result, 0);

  // Text and navigation.
  test::ExpectStrEq("KF8 title from record 0", azw3.title.c_str(), "KF8 Fixture Book");
  test::ExpectStrContains("KF8 first chapter text", azw3.text.c_str(), "CHAPTER1START lorem001");
  test::ExpectStrContains("KF8 later chapter text", azw3.text.c_str(), "CHAPTER2START");
  test::ExpectStrContains("KF8 split section text", azw3.text.c_str(), "SECTIONBODY");
  test::ExpectStrContains("KF8 last chapter end", azw3.text.c_str(), "CHAPTER3END");
  test::ExpectStrContains("KF8 decodes UTF-8 and entities", azw3.text.c_str(), "Café & tea KF8TEXT");
  test::ExpectTrue("KF8 head title is not book text",
                   azw3.text.find("Chapter One  Chapter One") == std::string::npos);
  test::ExpectTrue("KF8 text has no kindle: links",
                   azw3.text.find("kindle:") == std::string::npos &&
                       azw3.text.find("recindex") == std::string::npos);
  test::ExpectGt("KF8 spans pages", azw3.pages, 1);
  test::ExpectEq("KF8 NCX chapters", (int)azw3.chapters.size(), 3);
  const char *labels[] = {"Chapter One", "Chapter Two", "Chapter Three"};
  for (size_t i = 0; i < azw3.chapters.size() && i < 3; ++i) {
    test::ExpectStrEq("KF8 chapter title", azw3.chapters[i].title.c_str(), labels[i]);
    if (i)
      test::ExpectTrue("KF8 chapters follow source order",
                       azw3.chapters[i].page > azw3.chapters[i - 1].page);
  }

  // The same book as MOBI7: same words, chapters on the same pages.
  test::ExpectTrue("KF8 text equals MOBI7 text word for word",
                   Kf8Words(azw3.text) == Kf8Words(old7.text));
  test::ExpectEq("KF8 and MOBI7 page count", azw3.pages, old7.pages);
  test::ExpectEq("KF8 and MOBI7 chapter count", (int)azw3.chapters.size(), (int)old7.chapters.size());
  for (size_t i = 0; i < azw3.chapters.size() && i < old7.chapters.size(); ++i) {
    test::ExpectStrEq("KF8 and MOBI7 chapter title", azw3.chapters[i].title.c_str(),
                      old7.chapters[i].title.c_str());
    test::ExpectEq("KF8 and MOBI7 chapter page", azw3.chapters[i].page, old7.chapters[i].page);
  }
  // Uncompressed KF8 gives the same book as the PalmDOC one.
  test::ExpectTrue("uncompressed KF8 text", plain.text == azw3.text);
  test::ExpectEq("uncompressed KF8 chapters", (int)plain.chapters.size(), (int)azw3.chapters.size());

  // Images: the inline <img> resolves through the recindex path.
  test::ExpectEqU("KF8 inline image count", azw3.images, old7.images);
  test::ExpectEqU("KF8 has its inline image", azw3.images, 1);
  test::ExpectEq("KF8 image width", azw3.image_width, 400);
  test::ExpectEq("KF8 image height", azw3.image_height, 60);

  // A combo file keeps using its MOBI7 part: nothing of the KF8 path runs.
  test::ExpectFalse("combo is not a KF8-only file",
                    mobi_kf8::IsKf8File((dir + "/kf8-book-both.mobi").c_str()));
  test::ExpectFalse("MOBI7 is not KF8", mobi_kf8::IsKf8File((dir + "/kf8-book-old.mobi").c_str()));
  test::ExpectTrue("azw3 is KF8", mobi_kf8::IsKf8File((dir + "/kf8-book.azw3").c_str()));
  test::ExpectTrue("combo text equals MOBI7 text", both.text == old7.text);
  test::ExpectEq("combo chapter count", (int)both.chapters.size(), (int)old7.chapters.size());

  // Cover and metadata come from the KF8 record 0.
  {
    Text text;
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    cover_decode_calls = 0;
    test::ExpectEq("KF8 cover extracts",
                   mobi_parser::ExtractCover(&book, dir + "/kf8-book.azw3"), 0);
    test::ExpectEqU("KF8 cover decodes once", cover_decode_calls, 1);
    // The 160x240 portrait cover, not the 400x60 ornament inside the text.
    test::ExpectTrue("KF8 cover thumbnail exists", book.coverPixels != nullptr);
    test::ExpectTrue("KF8 cover is the portrait image", book.coverHeight > book.coverWidth);
    book.Close();
  }

  // Page cache: cold, then warm in a fresh Book; the key differs from the one
  // a MOBI7 source with the same name, size and time would get.
  {
    test::ExpectEq("KF8 open left one cache per book", (int)CacheFiles(cache_dir).size(), 4);
    const Kf8Outcome warm = OpenKf8(dir, "kf8-book.azw3");
    test::ExpectEq("warm KF8 open", warm.result, 0);
    test::ExpectTrue("warm KF8 text equals cold", warm.text == azw3.text);
    test::ExpectEq("warm KF8 chapters", (int)warm.chapters.size(), (int)azw3.chapters.size());
    test::ExpectEq("warm open reuses the cache", (int)CacheFiles(cache_dir).size(), 4);

    const std::string src = ReadFileBytes(dir + "/kf8-book.azw3");
    const std::string legacy = ReadFileBytes(dir + "/kf8-book-old.mobi");
    test::ExpectTrue("MOBI7 fits in the KF8 file size", legacy.size() < src.size());
    const std::string keyed = dir + "/keyed.mobi";
    WriteFileBytes(keyed, src);
    utimbuf times = {1700000000, 1700000000};
    utime(keyed.c_str(), &times);
    Text text;
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    page_cache_utils::PageCacheLayoutParams params =
        page_cache_utils::BuildLayoutParams(keyed.c_str(), 12, 0, 0, 0, 0, 0, 0, 0, 0, "");
    const std::string kf8_key = mobi_page_cache::CachePath(&book, keyed.c_str(), params);
    WriteFileBytes(keyed, legacy + std::string(src.size() - legacy.size(), '\0'));
    utime(keyed.c_str(), &times);
    const std::string mobi7_key = mobi_page_cache::CachePath(&book, keyed.c_str(), params);
    // Existing MOBI caches keep their key: the legacy token has no KF8 part,
    // and the KF8 key is that token with ":kf8-1" before the font identity.
    page_cache_utils::PageCacheLayoutParams legacy_params = params;
    legacy_params.variant_token =
        std::string("0:a") + (char)('0' + book.GetTextAlignMode()) +
        page_cache_utils::CompositionVariantToken(book.GetHyphenationPatternName());
    const std::string font_identity = CapturePageCacheFontIdentity(book.GetText());
    legacy_params.variant_token += font_identity;
    test::ExpectTrue("MOBI7 cache key is unchanged",
                     mobi7_key == page_cache_utils::BuildPageCachePath(
                                      cache_dir, ".mpc", keyed, legacy_params));
    legacy_params.variant_token =
        std::string("0:a") + (char)('0' + book.GetTextAlignMode()) +
        page_cache_utils::CompositionVariantToken(book.GetHyphenationPatternName()) +
        ":kf8-1" + font_identity;
    WriteFileBytes(keyed, src);
    utime(keyed.c_str(), &times);
    test::ExpectTrue("KF8 cache key carries the KF8 variant",
                     kf8_key == page_cache_utils::BuildPageCachePath(
                                    cache_dir, ".mpc", keyed, legacy_params));
    test::ExpectTrue("KF8 key is not empty", !kf8_key.empty());
    // Replacing a user's font file under the same name must not reuse pages
    // measured with the old one. Bundled fonts keep their existing key.
    Text fonts;
    fonts.font_files[0] = "LiberationSerif-Regular.ttf";
    const std::string bundled = CapturePageCacheFontIdentity(&fonts);
    fonts.font_file_size = 2000;
    test::ExpectTrue("bundled font identity ignores the file",
                     CapturePageCacheFontIdentity(&fonts) == bundled);
    fonts.font_files[0] = "MyFont.ttf";
    const std::string custom = CapturePageCacheFontIdentity(&fonts);
    fonts.font_file_size = 3000;
    test::ExpectTrue("replaced user font changes the identity",
                     CapturePageCacheFontIdentity(&fonts) != custom);
    test::ExpectTrue("KF8 pages are keyed apart from MOBI7", kf8_key != mobi7_key);
    remove(keyed.c_str());
  }

  // Broken KF8 files fail cleanly, with the right code.
  const std::string good = ReadFileBytes(dir + "/kf8-book.azw3");
  const unsigned rec0 = Kf8BE32(good, 78);
  auto record_at = [&](unsigned index) { return Kf8BE32(good, 78 + 8 * index); };
  // Error code of the MOBI parser itself, and the same file through dispatch.
  auto open_mutated = [&](const char *label, const std::string &bytes) {
    WriteFileBytes(dir + "/broken.azw3", bytes);
    Text text;
    MobiBufferReporter reporter;
    BookContext ctx;
    ctx.text = &text;
    ctx.status_reporter = &reporter;
    Book book(ctx);
    book.SetFolderName(dir.c_str());
    book.SetFileName("broken.azw3");
    book.PrepareForOpen();
    book.CaptureEbookImageSetting();
    const int code = mobi_parser::Parse(&book, (dir + "/broken.azw3").c_str());
    book.Close();
    test::ExpectTrue(label, book_parser::Open(&book) != 0);
    test::ExpectEq(label, book.GetPageCount(), 0);
    book.Close();
    return code;
  };
  {
    std::string m = good;
    m[rec0 + 13] = 2; // Mobipocket DRM
    test::ExpectEq("DRM KF8 keeps the DRM error", open_mutated("DRM", m), BOOK_ERR_PASSWORD);
  }
  {
    std::string m = good;
    Kf8PutBE32(&m, rec0 + 252, 0xFFFFFFFFu); // no SKEL index
    test::ExpectEq("KF8 without SKEL is unsupported", open_mutated("no SKEL", m), BOOK_ERR_UNSUPPORTED);
  }
  {
    std::string m = good;
    m[record_at(Kf8BE32(good, rec0 + 252))] = 'X'; // SKEL INDX magic
    test::ExpectEq("bad SKEL index is corrupt", open_mutated("bad SKEL", m), BOOK_ERR_CORRUPT);
  }
  {
    std::string m = good;
    m[record_at(Kf8BE32(good, rec0 + 248) + 1)] = 'X'; // first FRAG data record
    test::ExpectEq("bad FRAG index is corrupt", open_mutated("bad FRAG", m), BOOK_ERR_CORRUPT);
  }
  {
    std::string m = good;
    m[rec0 + 8] = 0;
    m[rec0 + 9] = 2; // only two text records: the text ends inside a skeleton
    test::ExpectTrue("short text fails", open_mutated("short text", m) != 0);
  }
  test::ExpectTrue("truncated KF8 fails",
                   open_mutated("truncated", good.substr(0, good.size() / 2)) != 0);
  test::ExpectTrue("tiny KF8 fails", open_mutated("tiny", good.substr(0, 90)) != 0);
  remove((dir + "/broken.azw3").c_str());

  // Larger glyphs than the default metrics: the pages of one layout chunk
  // share a start cursor, and the NCX position of a chapter that opens right
  // after a chunk boundary must not resolve to the last page of that run.
  // Here the heading's text lands just past the boundary, so the old lookup
  // picked a page four or more pages late and the heading search then found
  // the "Chapter Three" entry of the trailing contents list instead.
  {
    const std::string big_cache = dir + "/cache-big";
    mkdir(big_cache.c_str(), 0777);
    mobi_page_cache::SetCacheDirForTest(big_cache.c_str());
    const Kf8Outcome kf8 = OpenKf8(dir, "kf8-book.azw3", 16);
    const Kf8Outcome mobi7 = OpenKf8(dir, "kf8-book-old.mobi", 16);
    test::ExpectEq("large-glyph KF8 and MOBI7 page count", kf8.pages, mobi7.pages);
    test::ExpectEq("large-glyph KF8 chapters", (int)kf8.chapters.size(), 3);
    if (kf8.chapters.size() == 3 && mobi7.chapters.size() == 3) {
      test::ExpectTrue("chapter 3 marker found", kf8.marker_page >= 0);
      // The chapter opens on the page that holds its heading and first words.
      test::ExpectTrue("KF8 chapter 3 is not the contents page",
                       kf8.chapters[2].page < kf8.pages - 1);
      test::ExpectTrue("KF8 chapter 3 at its heading",
                       kf8.chapters[2].page == kf8.marker_page ||
                           kf8.chapters[2].page + 1 == kf8.marker_page);
      for (size_t i = 0; i < 3; ++i)
        test::ExpectEq("large-glyph KF8 and MOBI7 chapter page", kf8.chapters[i].page,
                       mobi7.chapters[i].page);
    }
  }

  mobi_page_cache::SetCacheDirForTest(nullptr);
  printf("PASS: KF8/AZW3 text, chapters, image, cover, cache key and corrupt files\n");
}


// A chapter whose TOC position lies inside a paragraph that fills several
// pages: all those pages share the paragraph's start cursor, so the chapter
// must be placed by its offset inside the run, on both tiers (MOBI7).
int FirstPageWithText(const PageData &pages, const char *needle) {
  const size_t n = strlen(needle);
  for (size_t p = 0; p < pages.size(); ++p)
    for (size_t i = 0; i + n <= pages[p].size(); ++i) {
      size_t k = 0;
      while (k < n && pages[p][i + k] == (u32)(unsigned char)needle[k])
        ++k;
      if (k == n)
        return (int)p;
    }
  return -1;
}

void TestMobi7ChapterInsideMultiPageParagraph() {
  const char *folder = getenv("TEST_MOBI_READING_DIR");
  test::ExpectTrue("MOBI fixture folder supplied", folder != nullptr);
  const std::string cache_dir = std::string(folder) + "/cache-midpara";
  mkdir(cache_dir.c_str(), 0777);
  mobi_page_cache::SetCacheDirForTest(cache_dir.c_str());
  const std::string path = std::string(folder) + "/midpara.mobi";
  for (int stream = 0; stream < 2; ++stream) {
    // Wider than the console's 240 px: there the chapter is misplaced. It is
    // located by its byte offset within the paragraph, and the ALPHA words (2
    // per line) fill pages faster per byte than the BETA ones (3 per line), so
    // chapter two lands on page 55 while its heading is on page 61.
    const StreamOutcome o = OpenMobiTier(path, stream != 0, false,
                                         path + ".scratch", 0, nullptr, 400);
    const char *tier = stream ? "stream" : "safe";
    test::ExpectEq((std::string(tier) + ": midpara opens").c_str(), o.result, 0);
    const int marker = FirstPageWithText(o.pages, "MIDCHAPTER");
    test::ExpectTrue((std::string(tier) + ": paragraph spans several pages").c_str(),
                     marker >= 3);
    test::ExpectEq((std::string(tier) + ": midpara chapters").c_str(),
                   (int)o.chapters.size(), 4);
    if (o.chapters.size() == 4) {
      // Chapter One's heading opens the same long chunk as the paragraph that
      // follows; it belongs on the page where that chunk starts.
      const int first = FirstPageWithText(o.pages, "ALPHA0001");
      test::ExpectTrue((std::string(tier) + ": chapter one at its heading page").c_str(),
                       first >= 0 && (o.chapters[0].page == first ||
                                      o.chapters[0].page + 1 == first));
      test::ExpectTrue((std::string(tier) + ": chapter two at its heading page").c_str(),
                       o.chapters[1].page == marker || o.chapters[1].page + 1 == marker);
    }
  }
  // A cache written by the previous release holds the old chapter pages: it
  // must be rejected and rebuilt once, and the rebuilt one must be reused.
  {
    Text text;
    CancelReporter reporter;
    BookContext ctx;
    ctx.text = &text;
    ctx.status_reporter = &reporter;
    for (const std::string &old : CacheFiles(cache_dir))
      remove(old.c_str());
    int chapter_two[3] = {-1, -1, -1};
    std::string cache_file;
    for (int pass = 0; pass < 3; ++pass) {
      if (pass == 2) {
        // Pretend the file is the previous indexed version.
        std::string bytes = ReadFileBytes(cache_file);
        test::ExpectEq("rebuilt cache is the new indexed version",
                       (int)(unsigned char)bytes[4],
                       (int)reflow_block_cache::Version(reflow_block_cache::Mobi));
        bytes[4] = 29;
        WriteFileBytes(cache_file, bytes);
      }
      Book book(ctx);
      book.SetFolderName(folder);
      book.SetFileName("midpara.mobi");
      test::ExpectEq("midpara opens", book_parser::Open(&book), 0);
      if (book.GetChapters().size() == 4)
        chapter_two[pass] = book.GetChapters()[1].page;
      book.Close();
      const std::vector<std::string> files = CacheFiles(cache_dir);
      test::ExpectEq("one cache file", (int)files.size(), 1);
      if (files.size() == 1)
        cache_file = files[0];
    }
    test::ExpectTrue("cold, warm and re-prepared chapter pages agree",
                     chapter_two[0] >= 0 && chapter_two[0] == chapter_two[1] &&
                         chapter_two[1] == chapter_two[2]);
    test::ExpectEq("stale cache rebuilt at the new version",
                   (int)(unsigned char)ReadFileBytes(cache_file)[4],
                   (int)reflow_block_cache::Version(reflow_block_cache::Mobi));
  }
  mobi_page_cache::SetCacheDirForTest(nullptr);
  printf("PASS: MOBI7 chapter inside a multi-page paragraph, both tiers\n");
}


// The preparation decides each chapter's page once, and the index uses it.
void TestMobiChapterHeadingPages() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  // One string per page, a line per heading or sentence.
  const char *pages[] = {
      "cover",
      "Contents\nPreface\nChapter 2: A Civil Mission\nChapter 9: The Trade\nPart One",
      "prose that runs on\nand on",
      "end of the foreword\nChapter 2\nA Civil Mission\nmore prose",
      "Preface\nI began writing this\nsome prose\nand some more",
      "some more prose\nand the last of it\nChapter 9",
      "The trade went on\nmore prose",
      "prose"};
  for (const char *source : pages) {
    std::vector<u32> buf(source, source + strlen(source));
    book.AppendPage()->SetBuffer(buf.data(), (int)buf.size());
  }
  std::vector<u32> cursors;
  for (u32 i = 0; i < 8; ++i)
    cursors.push_back(i * 100);
  const std::vector<std::pair<u32, u32> > map = {{0u, 0u}, {800u, 800u}};
  const mobi_toc_finalize::FinalizeCallbacks hooks =
      mobi_book_hooks::Make().make_finalize_callbacks();
  const mobi_toc_apply::BuildCallbacks callbacks = {
      hooks.normalize_heading_needle, hooks.page_has_heading_needle,
      hooks.add_chapter_at_page_if_unique};
  // Every position is an estimate one or more pages short.
  const std::vector<mobi_structured_toc_parser::MobiStructuredTocEntry> toc = {
      {"Preface", 210u, 0},
      {"Chapter 2: A Civil Mission", 220u, 0},
      {"Chapter 9: The Trade", 410u, 0},
      {"Part One", 700u, 0}};
  size_t direct = 0;
  mobi_toc_apply::BuildChaptersFromStructuredToc(
      &book, toc, 800u, &direct, true, map, cursors, callbacks, nullptr);
  const std::vector<ChapterEntry> &chapters = book.GetChapters();
  test::ExpectEq("every entry has its own page", (int)chapters.size(), 4);
  if (chapters.size() != 4)
    return;
  test::ExpectEq("not the list of contents", (int)chapters[0].page, 4);
  test::ExpectEq("a title whose colon is a line break", (int)chapters[1].page, 3);
  test::ExpectEq("a label that ends its page", (int)chapters[2].page, 5);
  printf("PASS: MOBI chapter heading pages\n");
}


// Inline links of MOBI/AZW3 bodies: <a filepos=N> becomes a selectable link
// whose target page comes from the same position map as the TOC.
struct LinkOutcome {
  int result = -1;
  PageData pages;
  std::vector<unsigned> link_counts;
  std::vector<std::string> hrefs;
  std::vector<int> target_pages; // -1: the href resolves to no page
  bool from_cache = false;
};

void CollectLinks(Book *book, LinkOutcome *out) {
  for (int p = 0; p < book->GetPageCount(); ++p)
    out->link_counts.push_back(book->ReflowPageLinkCount(p));
  for (unsigned i = 1; i <= book->GetInlineLinkHrefCount(); ++i) {
    out->hrefs.push_back(*book->GetInlineLinkHref((u16)i));
    u16 page = 0;
    out->target_pages.push_back(
        book->FindChapterAnchorPage(out->hrefs.back(), &page) ? (int)page : -1);
  }
}

LinkOutcome PrepareLinks(const std::string &path, bool stream) {
  LinkOutcome out;
  Text text;
  CancelReporter reporter;
  BookContext ctx;
  ctx.text = &text;
  ctx.status_reporter = &reporter;
  Book book(ctx);
  const size_t slash = path.find_last_of('/');
  book.SetFolderName(path.substr(0, slash).c_str());
  book.SetFileName(path.substr(slash + 1).c_str());
  book.PrepareForOpen();
  book.CaptureEbookImageSetting();
  mobi_parser::Preparation prep;
  reflow_open_profile::Profile profile = stream
                                             ? reflow_open_profile::StreamProfile()
                                             : reflow_open_profile::SafeProfile();
  if (!prep.Begin(&book, path))
    return out;
  prep.SetProfile(&profile);
  prep.SetScratchBase(path + ".links-scratch");
  ReflowPreparation::Result r;
  unsigned steps = 0;
  do {
    r = prep.Step();
  } while (r == ReflowPreparation::Pending && ++steps < 5000000);
  out.result = r == ReflowPreparation::Complete ? 0 : (int)r + 1;
  if (r == ReflowPreparation::Complete) {
    out.pages = CapturePageData(&book);
    CollectLinks(&book, &out);
  }
  return out;
}

LinkOutcome OpenLinks(const std::string &folder, const char *name, int pixel_size = 0) {
  LinkOutcome out;
  Text text;
  if (pixel_size)
    text.SetPixelSize((u8)pixel_size);
  CancelReporter reporter;
  BookContext ctx;
  ctx.text = &text;
  ctx.status_reporter = &reporter;
  Book book(ctx);
  book.SetFolderName(folder.c_str());
  book.SetFileName(name);
  out.result = book_parser::Open(&book);
  if (out.result == 0) {
    out.from_cache = book.HasReflowPageCache();
    out.pages = CapturePageData(&book);
    CollectLinks(&book, &out);
  }
  book.Close();
  return out;
}

// One link on `from_page` (the page holding `link_text`) that resolves to the
// page holding `target_text`.
void ExpectLink(const std::string &label, const LinkOutcome &o,
                const char *link_text, const char *target_text) {
  test::ExpectEq((label + ": opens").c_str(), o.result, 0);
  const int from = FirstPageWithText(o.pages, link_text);
  const int to = FirstPageWithText(o.pages, target_text);
  test::ExpectTrue((label + ": link and target pages exist").c_str(), from >= 0 && to >= 0);
  if (from < 0 || to < 0)
    return;
  int starts = 0;
  for (size_t i = 0; i < o.pages[from].size(); ++i)
    if (o.pages[from][i] == TEXT_LINK_START)
      ++starts;
  test::ExpectEq((label + ": link tokens on the page of " + link_text).c_str(),
                 starts, 1);
  test::ExpectTrue((label + ": the page reports its selectable link").c_str(),
                   o.link_counts[from] >= 1);
  test::ExpectTrue((label + ": link target resolves").c_str(),
                   !o.target_pages.empty());
  // The link on that page: the id follows its start token.
  int target = -2;
  for (size_t i = 0; i + 1 < o.pages[from].size(); ++i)
    if (o.pages[from][i] == TEXT_LINK_START) {
      const u32 id = o.pages[from][i + 1];
      target = id >= 1 && id <= o.target_pages.size() ? o.target_pages[id - 1] : -3;
      break;
    }
  const bool found = target == to;
  test::ExpectTrue((label + ": a link resolves to the page of " + target_text).c_str(), found);
}

void TestMobiInlineLinks() {
  const char *folder = getenv("TEST_MOBI_READING_DIR");
  const char *kf8 = getenv("TEST_KF8_DIR");
  test::ExpectTrue("link fixture folders supplied", folder && kf8);
  const std::string cache_dir = std::string(folder) + "/cache-links";
  mkdir(cache_dir.c_str(), 0777);
  mobi_page_cache::SetCacheDirForTest(cache_dir.c_str());
  const std::string path = std::string(folder) + "/links.mobi";
  for (int stream = 0; stream < 2; ++stream) {
    const std::string tier = stream ? "stream links.mobi" : "safe links.mobi";
    const LinkOutcome o = PrepareLinks(path, stream != 0);
    ExpectLink(tier + " forward", o, "SEENOTE", "NOTETARGET");
    ExpectLink(tier + " back", o, "BACKTOSTART", "Links");
    unsigned total = 0;
    for (size_t i = 0; i < o.link_counts.size(); ++i)
      total += o.link_counts[i];
    test::ExpectEq((tier + ": two links in the book").c_str(), (int)total, 2);
    test::ExpectEq((tier + ": two hrefs").c_str(), (int)o.hrefs.size(), 2);
  }
  // Cold open through the parser writes the cache; the warm open reads it back.
  const LinkOutcome cold = OpenLinks(folder, "links.mobi");
  ExpectLink("cold links.mobi", cold, "SEENOTE", "NOTETARGET");
  {
    // A cache of the previous release (v30) has no link data: it is rebuilt
    // once, the links appear and the rebuilt file is served afterwards.
    const std::vector<std::string> files = CacheFiles(cache_dir);
    test::ExpectEq("one links cache", (int)files.size(), 1);
    if (files.size() == 1) {
      std::string bytes = ReadFileBytes(files[0]);
      test::ExpectEq("links cache has the current version",
                     (int)(unsigned char)bytes[4],
                     (int)reflow_block_cache::Version(reflow_block_cache::Mobi));
      bytes[4] = 30;
      WriteFileBytes(files[0], bytes);
      const LinkOutcome rebuilt = OpenLinks(folder, "links.mobi");
      ExpectLink("rebuilt links.mobi", rebuilt, "SEENOTE", "NOTETARGET");
      test::ExpectFalse("v30 cache is not served", rebuilt.from_cache);
      test::ExpectEq("rebuilt links cache has the current version",
                     (int)(unsigned char)ReadFileBytes(CacheFiles(cache_dir)[0])[4],
                     (int)reflow_block_cache::Version(reflow_block_cache::Mobi));
    }
  }
  const LinkOutcome warm = OpenLinks(folder, "links.mobi");
  ExpectLink("warm links.mobi", warm, "SEENOTE", "NOTETARGET");
  test::ExpectTrue("warm links.mobi came from the page cache", warm.from_cache);
  test::ExpectTrue("warm open keeps the links", warm.link_counts == cold.link_counts &&
                                                     warm.hrefs == cold.hrefs &&
                                                     warm.target_pages == cold.target_pages);
  // The calibre books: chapter one links to the "Section Marker" of chapter two.
  const std::string kf8_cache = std::string(kf8) + "/cache-links";
  mkdir(kf8_cache.c_str(), 0777);
  mobi_page_cache::SetCacheDirForTest(kf8_cache.c_str());
  const char *books[2] = {"kf8-book.azw3", "kf8-book-old.mobi"};
  for (int b = 0; b < 2; ++b) {
    const LinkOutcome c = OpenLinks(kf8, books[b]);
    ExpectLink(std::string("cold ") + books[b], c, "marker", "Section Marker");
    const LinkOutcome w = OpenLinks(kf8, books[b]);
    ExpectLink(std::string("warm ") + books[b], w, "marker", "Section Marker");
    test::ExpectTrue((std::string("warm from cache ") + books[b]).c_str(), w.from_cache);
    test::ExpectTrue((std::string("warm keeps links ") + books[b]).c_str(),
                     w.link_counts == c.link_counts && w.target_pages == c.target_pages);
  }
  mobi_page_cache::SetCacheDirForTest(nullptr);
  printf("PASS: MOBI7 and AZW3 inline links, both tiers, cold and warm\n");
}

// Opening a book, also from its page cache, shows what the library shows.
struct BibliographicCase {
  const char *file;
  const char *title, *author, *subjects;
};

static void ExpectBibliography(Book &book, const BibliographicCase &c,
                               const std::string &when) {
  const std::string name = std::string(c.file) + " " + when;
  test::ExpectStrEq((name + ": title").c_str(), book.GetTitle(), c.title);
  test::ExpectStrEq((name + ": author").c_str(), book.GetAuthor().c_str(),
                    c.author);
  test::ExpectStrEq((name + ": subjects").c_str(), book.GetSubjects().c_str(),
                    c.subjects);
}

static void OpenAs(const BibliographicCase &c, const std::string &dir,
                   bool index, const std::string &when) {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  book.SetFolderName(dir);
  book.SetFileName(c.file);
  book.SetTitle(c.file); // the library's placeholder
  book.format = app_flow_utils::DetectBookFormat(c.file);
  if (index) {
    test::ExpectEq((std::string(c.file) + " indexes").c_str(),
                   book_parser::Index(&book), 0);
    ExpectBibliography(book, c, when + ", indexed");
  }
  test::ExpectEq((std::string(c.file) + " opens").c_str(),
                 book_parser::Open(&book), 0);
  test::ExpectGt("opening paginates", (int)book.GetPageCount(), 0);
  ExpectBibliography(book, c, when);
  book.Close();
}

void TestOpeningKeepsLibraryMetadata() {
  const char *env = getenv("TEST_OPENING_METADATA_DIR");
  test::ExpectTrue("metadata fixture folder supplied", env != nullptr);
  const std::string dir = env;
  char previous[4096];
  test::ExpectTrue("working directory", getcwd(previous, sizeof(previous)));
  const BibliographicCase cases[] = {
      {"two.epub", "First title", "Ann Alpha; Bob Beta",
       "History; Travel"},
      {"two.mobi", "Updated title", "Ann Alpha; Bob Beta", ""}};
  for (int index = 1; index >= 0; --index) {
    const std::string work = dir + (index ? "/indexed" : "/plain");
    mkdir(work.c_str(), 0700);
    test::ExpectEq("isolated SD", chdir(work.c_str()), 0);
    mkdir("sdmc:", 0700);
    mkdir("sdmc:/3ds", 0700);
    mkdir("sdmc:/3ds/3dslibris", 0700);
    mkdir("sdmc:/3ds/3dslibris/cache", 0700);
    mkdir("sdmc:/3ds/3dslibris/cache/meta", 0700);
    mobi_page_cache::SetCacheDirForTest((work + "/mobi").c_str());
    for (const BibliographicCase &c : cases) {
      OpenAs(c, dir, index != 0, "first opening");
      BibliographicCase cached = c;
      // A MOBI page cache holds no author and opening from it does not read
      // the book again, so an unindexed one has none until it is indexed.
      if (!index && std::string(c.file) == "two.mobi")
        cached.author = "";
      OpenAs(cached, dir, false, "reopened from the cache");
      if (index)
        OpenAs(c, dir, true, "indexed again");
    }
  }
  // Cached before the library ever read the book: the cache holds the file name.
  fb2_page_cache::SetCacheDirForTest((dir + "/plain/fb2").c_str());
  const BibliographicCase before = {"late.fb2", "late.fb2", "", ""};
  const BibliographicCase after = {"late.fb2", "Real title", "", ""};
  OpenAs(before, dir, false, "first opening");
  OpenAs(after, dir, true, "indexed afterwards");
  mobi_page_cache::SetCacheDirForTest(nullptr);
  fb2_page_cache::SetCacheDirForTest(nullptr);
  test::ExpectEq("working directory restored", chdir(previous), 0);
}

// EPUB v29 and MOBI v28: a header, one page reading "OLD", no search events.
// Releases up to 4.1.3 could read these but never wrote them, and their pages
// lack what later layouts carry, so a file like this is parsed again.
void TestOldPageCacheIsRefused() {
  const char *root = getenv("TEST_CBZ_READING_DIR");
  const std::string directory = std::string(root) + "/old-page-cache";
  mkdir(directory.c_str(), 0777);
  epub_page_cache::SetCacheDirForTest(directory.c_str());
  mobi_page_cache::SetCacheDirForTest(directory.c_str());
  const std::string books = TEST_FIXTURES_DIR "/books";
  const struct {
    std::string folder, name;
    u32 magic;
    u16 version;
  } cases[] = {
      {books, "basic.epub", 0x45504347U, 29},
      {getenv("TEST_MOBI_READING_DIR"), "palmdoc.mobi", 0x4d504347U, 28},
  };
  for (const auto &c : cases) {
    Text text;
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    book.SetFolderName(c.folder.c_str());
    book.SetFileName(c.name.c_str());
    book.format = app_flow_utils::DetectBookFormat(c.name.c_str());
    ReflowPreparation prep;
    auto open = [&]() {
      test::ExpectTrue((c.name + ": begins").c_str(),
                       prep.Begin(&book, c.folder + "/" + c.name, 0));
      while (prep.Step() == ReflowPreparation::Pending) {}
      test::ExpectTrue((c.name + ": opens").c_str(),
                       prep.GetResult() == ReflowPreparation::Complete);
    };
    open();
    const int pages = book.GetPageCount();
    const auto expected = CapturePageData(&book);
    const std::vector<std::string> files = CacheFiles(directory);
    test::ExpectEq((c.name + ": one cache file").c_str(), (int)files.size(), 1);
    const std::string current = ReadFileBytes(files[0]);
    book.Close();

    std::string old;
    auto put = [&old](u32 value, size_t size) {
      old.append(reinterpret_cast<const char *>(&value), size);
    };
    put(c.magic, 4);
    put(c.version, 2);
    put(0, 2);  // title length
    put(1, 4);  // pages
    old.append(32 - old.size(), 0); // no chapters, pictures or links
    put(3, 2);
    for (const char letter : {'O', 'L', 'D'})
      put(letter, 4);
    put(0, 2);  // search events
    WriteFileBytes(files[0], old);

    open();
    test::ExpectEq((c.name + ": parsed again").c_str(), book.GetPageCount(), pages);
    test::ExpectTrue((c.name + ": no old page").c_str(),
                     CapturePageData(&book) == expected);
    test::ExpectTrue((c.name + ": current cache written").c_str(),
                     ReadFileBytes(files[0]).substr(0, 6) == current.substr(0, 6));
    book.Close();
    remove(files[0].c_str());
    remove((files[0] + ".bak").c_str());
  }
  epub_page_cache::SetCacheDirForTest(nullptr);
  mobi_page_cache::SetCacheDirForTest(nullptr);
}

#include "format_list_cases.h"

// A page closed in the middle of a right-to-left paragraph keeps its direction,
// whatever closed it: a picture with a page of its own, or a full page.
void TestPlainPagesKeepTheParagraphDirection() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  // 100x600: taller than a screen.
  test::ExpectTrue("store picture", book.StoreFb2InlineImage("tall",
      "iVBORw0KGgoAAAANSUhEUgAAAGQAAAJYCAAAAAApfzdzAAAAH0lEQVR42u3BAQEAAACCIP+vb"
      "kQoAAAAAAAAAAAAng1aOAABN/uSUAAAAABJRU5ErkJggg=="));
  const u16 id = book.RegisterInlineImage("fb2:tall");
  unsigned char hi = 0, lo = 0;
  test::ExpectTrue("picture id", mobi_image_token::Encode(id, &hi, &lo));
  std::string words;
  for (int i = 0; i < 40; ++i)
    words += "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d ";
  std::string source = words;
  source += (char)TEXT_IMAGE;
  source += (char)hi;
  source += (char)lo;
  source += words + "\n";
  test::ExpectEq("plain text parses",
                 (int)plain_parser::ParseBuffer(&book, source, false), 0);
  bool picture_seen = false, after_picture = false;
  for (int n = 0; n < book.GetPageCount(); ++n) {
    const u32 *buf = book.GetPage(n)->GetBuffer();
    const int len = book.GetPage(n)->GetLength();
    bool marked = false;
    for (int i = 0; i < len; i = text_token_utils::NextToken(buf, len, i)) {
      if (buf[i] == TEXT_PARAGRAPH_RTL)
        marked = true;
      if (buf[i] == TEXT_IMAGE)
        picture_seen = true;
      if (buf[i] >= 0x5d0 && buf[i] <= 0x5ea) {
        test::ExpectTrue(("direction on page " + std::to_string(n)).c_str(),
                         marked);
        after_picture = after_picture || picture_seen;
      }
    }
  }
  test::ExpectTrue("Hebrew follows the picture", after_picture);
}

// Kept line breaks end the paragraph: each line has its own direction, whether
// it may wrap or not.
void TestPreformattedLinesHaveTheirOwnDirection() {
  for (const char *space : {"pre", "pre-wrap", "pre-line"}) {
    Text text;
    BookContext ctx;
    ctx.text = &text;
    Book book(ctx);
    parsedata_t parsed;
    parse_init(&parsed);
    parsed.ts = &text;
    parsed.book = &book;
    parsed.pen.x = text.margin.left;
    parsed.pen.y = text.margin.top + text.GetHeight();
    const std::string style = std::string("white-space: ") + space;
    const char *attr[] = {"style", style.c_str(), nullptr};
    const char *source = "abc\n\xd7\xa9\xd7\x9c\nxyz";
    const char *none[] = {nullptr};
    xml::book::start(&parsed, "body", none);
    xml::book::start(&parsed, "p", attr);
    xml::book::chardata(&parsed, source, (int)strlen(source));
    xml::book::end(&parsed, "p");
    bool rtl = false;
    int checked = 0;
    for (int i = 0; i < parsed.buflen;
         i = text_token_utils::NextToken(parsed.buf, parsed.buflen, i)) {
      const u32 c = parsed.buf[i];
      if (c == TEXT_PARAGRAPH_RTL)
        rtl = true;
      else if (c == TEXT_PARAGRAPH_LTR)
        rtl = false;
      else if (c == 'a' || c == 'x' || c == 0x5e9) {
        test::ExpectEq((std::string(space) + " direction of a line").c_str(),
                       rtl, c == 0x5e9);
        ++checked;
      }
    }
    test::ExpectEq("all three lines written", checked, 3);
  }
}

// The page does not scroll sideways: a long line of white-space: pre is broken
// like any other, and nothing of it is lost.
void TestLongPreLineIsBroken() {
  Text text;
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  parsedata_t parsed;
  parse_init(&parsed);
  parsed.ts = &text;
  parsed.book = &book;
  parsed.pen.x = text.margin.left;
  parsed.pen.y = text.margin.top + text.GetHeight();
  const char *attr[] = {"style", "white-space: pre", nullptr};
  const char *none[] = {nullptr};
  std::string source;
  for (int i = 0; i < 30; ++i)
    source += "abcd ";
  xml::book::start(&parsed, "body", none);
  xml::book::start(&parsed, "p", attr);
  xml::book::chardata(&parsed, source.c_str(), (int)source.size());
  xml::book::end(&parsed, "p");
  const int room =
      text.display.width - text.margin.left - text.margin.right;
  int width = 0, widest = 0, letters = 0;
  for (int i = 0; i < parsed.buflen;
       i = text_token_utils::NextToken(parsed.buf, parsed.buflen, i)) {
    const u32 c = parsed.buf[i];
    if (c == '\n')
      width = 0;
    else if (c >= 'a' && c <= 'd') {
      width += text.GetAdvance(c);
      ++letters;
    } else if (c == ' ')
      width += text.GetAdvance(' ');
    if (c != ' ')
      widest = std::max(widest, width);
  }
  test::ExpectTrue("no line passes the margin", widest <= room);
  test::ExpectEq("every letter is there", letters, 120);
}

// Without space between paragraphs nothing ended the line above a rule, which
// was then drawn across its text.
void TestRuleHasItsOwnRow() {
  Text text;
  BookContext ctx;
  const unsigned char spacing = 0;
  ctx.text = &text;
  ctx.paragraph_spacing = &spacing;
  Book book(ctx);
  parsedata_t parsed;
  parse_init(&parsed);
  parsed.ts = &text;
  parsed.book = &book;
  parsed.pen.x = text.margin.left;
  parsed.pen.y = text.margin.top + text.GetHeight();
  const char *attr[] = {"style", "margin: 0", nullptr};
  const char *none[] = {nullptr};
  xml::book::start(&parsed, "body", none);
  xml::book::start(&parsed, "p", attr);
  xml::book::chardata(&parsed, "above", 5);
  xml::book::end(&parsed, "p");
  xml::book::start(&parsed, "hr", attr);
  xml::book::end(&parsed, "hr");
  int breaks = 0;
  bool rule = false;
  for (int i = 0; i < parsed.buflen && !rule;
       i = text_token_utils::NextToken(parsed.buf, parsed.buflen, i)) {
    breaks += parsed.buf[i] == '\n';
    rule = parsed.buf[i] == TEXT_HR_BOUNDS;
  }
  test::ExpectTrue("the rule is drawn", rule);
  test::ExpectEq("the line above it has ended", breaks, 1);
}

// Every check of whether a row still fits uses the limit that text does: a
// block does not start below it, and a heading is not left beyond it.
void TestOneScreenLimit() {
  Text text;
  text.SetPixelSize(24);
  BookContext ctx;
  ctx.text = &text;
  Book book(ctx);
  const text_render_layout_utils::ReadingScreenMetrics metrics =
      text_render_layout_utils::ResolveReadingScreenMetricsForOrientation(
          book.GetOrientation(), 1, text.margin.bottom,
          text_render_layout_utils::ResolveCompactReadingBottomMargin(
              text.margin.bottom));
  const int limit =
      metrics.max_height -
      text_render_layout_utils::ApplyLineHeightPaginationGuard(
          metrics.bottom_margin, text.GetHeight());
  const int step = text.GetHeight() + text.linespacing;
  parsedata_t parsed;
  parse_init(&parsed);
  parsed.ts = &text;
  parsed.book = &book;
  parsed.pen.x = text.margin.left;
  parsed.pen.y = text.margin.top + text.GetHeight();
  const char *none[] = {nullptr};
  xml::book::start(&parsed, "body", none);
  xml::book::start(&parsed, "p", none);
  xml::book::chardata(&parsed, "A", 1);
  parsed.screen = 1;
  // The next row is one pixel too low.
  parsed.pen.y = limit - step + 1;
  book_xml_element_style::EnsureBlockBoundaryBeforeBlockStart(&parsed, "div",
                                                              "test");
  test::ExpectTrue("block boundary stays within the text limit",
                   parsed.pen.y <= limit);
  // A heading of one line and the two rows under it, one pixel too low.
  parse_reset_page_buffer(&parsed);
  parse_append_page_byte(&parsed, 'A');
  parsed.screen = 1;
  parsed.linebegan = false;
  parsed.pen.y = limit - (2 * step + text.GetHeight()) + 1;
  plain_parser::MakeContinueCallbacks().apply_heading_keep_with_next(&parsed, 1,
                                                                     0);
  test::ExpectEq("plain text heading moves to the next screen", parsed.screen,
                 0);
}

// The first row of every screen has the height of the book's letters, whatever
// opened the screen and whatever it starts with, and Page::Draw puts it where
// the paginator counted it.
void TestFirstRowOfAScreenIsDrawnWherePaginated() {
  // The app draws no letters over 20 px; the stand-in would.
  const char *big[] = {"style", "font-size:140%;margin:0", nullptr};
  const char *small[] = {"style", "font-size:60%;margin:0", nullptr};
  const char *plain[] = {"style", "margin:0", nullptr};
  const char *none[] = {nullptr};
  for (int screen = 0; screen < 2; ++screen)
    for (const char **outer : {big, small})
      for (const char *how : {"inside", "after", "starts", "heading", "mixed"}) {
        const std::string kind = how;
        Text text;
        text.capture_rendered_text = true;
        text.SetPixelSize(14);
        std::vector<u16> top(400 * 400), bottom(400 * 400);
        text.screentop = top.data();
        text.screenbottom = bottom.data();
        BookContext ctx;
        ctx.text = &text;
        Book book(ctx);
        parsedata_t parsed;
        parse_init(&parsed);
        parsed.ts = &text;
        parsed.book = &book;
        parsed.base_font_size_px = 14;
        parsed.pen.x = text.margin.left;
        parsed.pen.y = text.margin.top + text.GetHeight();
        const auto start = [&](const char *name, const char **attr) {
          xml::book::start(&parsed, name, attr);
        };
        const auto end = [&](const char *name) {
          xml::book::end(&parsed, name);
        };
        const auto next_screen = [&]() {
          do
            book_xml_screen_advance::ForcePageBreak(&parsed);
          while (parsed.screen != screen);
        };
        start("body", none);
        start("p", plain);
        xml::book::chardata(&parsed, "A", 1);
        end("p");
        const char *word = kind == "mixed" ? "\xd7\xa9 Z" : "Z";
        if (kind == "inside") {
          // The screen opens inside the element.
          start("div", outer);
          xml::book::chardata(&parsed, "B", 1);
          next_screen();
          xml::book::chardata(&parsed, "Z", 1);
        } else if (kind == "after") {
          // The element ends just as the screen opens.
          start("div", outer);
          xml::book::chardata(&parsed, "B", 1);
          next_screen();
          end("div");
          start("p", plain);
          xml::book::chardata(&parsed, "Z", 1);
          end("p");
        } else {
          next_screen();
          if (kind == "heading")
            start("h1", outer);
          else
            start("div", outer);
          xml::book::chardata(&parsed, word, (int)strlen(word));
          if (kind == "mixed") {
            // Right to left, the size at the end of the line is drawn first.
            end("div");
            xml::book::chardata(&parsed, " Y", 2);
          }
        }
        if (parsed.stacksize > 1 && kind != "after")
          end("div");
        const int paginated = parsed.pen.y;
        while (parsed.stacksize)
          end("div");
        book_xml_screen_advance::ClosePage(&parsed);
        text.SetPixelSize(14);
        Page *page = book.GetPage(book.GetPageCount() - 1);
        page->Draw(&text);
        const std::string label = kind + (outer == big ? " big" : " small") +
                                  " screen " + std::to_string(screen);
        int y = -1;
        for (const Text::RenderedGlyph &g : text.rendered_glyphs)
          if (g.codepoint == 'Z') {
            y = g.y;
            test::ExpectTrue((label + " is not cut at the top").c_str(),
                             g.y - g.height >= 0);
          }
        test::ExpectEq((label + " first row has the book's height").c_str(), y,
                       text.margin.top + 14);
        test::ExpectEq((label + " drawn where paginated").c_str(), y,
                       paginated);
      }
}

int main(int argc, char **argv) {
  if(argc==2) {
    if(std::string(argv[1])=="plain-direction") TestPlainPagesKeepTheParagraphDirection();
    else
    if(std::string(argv[1])=="old-page-cache") TestOldPageCacheIsRefused();
    else if(std::string(argv[1])=="mobi-lookahead") TestMobiLookaheadEnd();
    else if(std::string(argv[1])=="reflow-preparation") TestSharedReflowPreparation();
    else if(std::string(argv[1])=="format-lists") TestFormatListsAgree();
    else if(std::string(argv[1])=="inline-zip") TestInlineZipLifetime();
    else if(std::string(argv[1])=="fb2-storage") TestFb2ResourceStorageLimitsAndRecovery();
    else if(std::string(argv[1])=="docx") {
      TestDocxReading();
      TestDocxImageSource();
      TestDocxPreparation();
      TestDocxWrapsAfterStyleChange();
      TestDocxDrawsEveryWord();
      TestDocxLosesNoLine();
      TestDocxTextBoxes();
      TestDocxChapterIndex();
      TestDocxStatedDirection();
  TestSharedWrapping();
      TestDocxBlocks();
      TestDocxPictureInSentence();
  TestDocxPackageParts();
      TestDocxPictureSizes();
      TestDocxTables();
      TestDocxPageBreaks();
      TestDocxNumbering();
      TestDocxRich();
      TestDocxAlignment();
      TestDocxHyphenation();
      TestDocxAroundJustified();
      TestDocxParagraphSpacing();
      TestDocxNothingPastTheEdge();
      TestOdtLayout();
    }
    else if(std::string(argv[1])=="odt-titles") TestOdtChapterTitles();
    else if(std::string(argv[1])=="markdown-chapters") TestMarkdownChapters();
    else if(std::string(argv[1])=="odt-damaged") TestDamagedOdtError();
    else if(std::string(argv[1])=="odt-hidden") TestOdtHiddenText();
    else if(std::string(argv[1])=="image-overlap") TestImagePagesDoNotCoverText();
    else if(std::string(argv[1])=="opening-metadata") TestOpeningKeepsLibraryMetadata();
    else if(std::string(argv[1])=="fb2-notes") TestFb2NoteLinks();
    else if(std::string(argv[1])=="fb2-language") TestFb2LanguageOnFirstOpen();
    else if(std::string(argv[1])=="pre-margins") TestPreWrapKeepsBlockMargins();
    else if(std::string(argv[1])=="image-toggle") TestDisableEbookImages();
    else if(std::string(argv[1])=="image-percent")
      TestImagePathsWithPercentEncoding();
    else if (std::string(argv[1]) == "figure-transition")
      TestLateFigureScreenTransition();
    else if(std::string(argv[1])=="reading-geometry") TestReadingGeometryParserBoundaries();
    else if(std::string(argv[1])=="image-cache") TestInlineImageCacheRetainsDistinctDimensions();
    else if(std::string(argv[1])=="opaque-cache") TestOpaqueInlineCacheBudget();
    else if(std::string(argv[1])=="image-widths") TestRepeatedImageWidthsRemainPerOccurrence();
    else if(std::string(argv[1])=="toc-cache") TestWarmEpubTocRepair();
    else if(std::string(argv[1])=="mobi-diagnostics") TestMobiParseCloseCachedReopenAndRecovery();
    else if(std::string(argv[1])=="mobi-stream") TestMobiStreamIdentity();
    else if(std::string(argv[1])=="kf8") TestKf8Reading();
    else if(std::string(argv[1])=="mobi-links") TestMobiInlineLinks();
    else if(std::string(argv[1])=="mobi-headings") TestMobiChapterHeadingPages();
    else if(std::string(argv[1])=="mobi7-midpara") TestMobi7ChapterInsideMultiPageParagraph();
    else if(std::string(argv[1])=="stream-persistence") TestStreamPersistenceFailure();
    else if(std::string(argv[1])=="page-alignment") {
      TestPageAlignmentRedrawMeasurements();
      TestPageAlignmentCacheInvalidation();
      TestOnlyScreenBreakChangesScreen();
      TestLineBreakInsideScriptKeepsLineHeight();
      TestPageJustifyRendering();
    }
    else return 2;
    return 0;
  }
  TestMobiLookaheadEnd();
  TestSharedReflowPreparation();
  TestInlineZipLifetime();
  TestImagePathsWithPercentEncoding();
  TestPageFontFaceTransitions();
  TestTokenArgumentsAreNotReadAsText();
  TestFullPageBufferLosesNoText();
  TestSizeChangeKeepsTheBlankLine();
  TestPictureClearsLargerLettersAbove();
  TestOpaqueInlineCacheBudget();
  TestOnlyScreenBreakChangesScreen();
  TestPageAlignmentRedrawMeasurements();
  TestPageAlignmentCacheInvalidation();
  TestLineBreakInsideScriptKeepsLineHeight();
  TestPageJustifyRendering();
  TestRepeatedInlineImageWidthsAndCachedDraw();
  TestCoverHeaderPreflight();
  TestOdtAndPlainAllocationRecovery();
  TestXmlAllocationFailureAndRecovery();
  TestZippedFb2MatchesPlain();
  TestReadingGeometryParserBoundaries();
  TestFb2ResourceStorageLimitsAndRecovery();
  TestInlineImageCacheRetainsDistinctDimensions();
  TestRepeatedImageWidthsRemainPerOccurrence();
  TestLateFigureScreenTransition();
  TestOriginalImageResourceAndDrawBounds();
  TestImageResourcesAcrossBookFormats();
  TestImagePagesDoNotCoverText();
  TestDispatchContentAndCloseBetweenFormats();
  TestDisableEbookImages();
  TestOdtSearch();
  TestOdtChapterTitles();
  TestMarkdownChapters();
  TestMarkdownKeepWithNext();
  TestDamagedOdtError();
  TestOdtHiddenText();
  TestDocxReading();
  TestDocxImageSource();
  TestDocxPreparation();
  TestDocxWrapsAfterStyleChange();
  TestDocxDrawsEveryWord();
  TestDocxLosesNoLine();
  TestDocxTextBoxes();
  TestDocxChapterIndex();
  TestSharedWrapping();
  TestDocxBlocks();
  TestDocxPackageParts();
  TestPictureStaysOnTheRowItWasPaginated();
  TestPictureWordsAreNeverCutByThePageLimit();
  TestAlignedTextKeepsTheBlockRightMargin();
  TestJustifiedLineStartingInSuperscriptStaysOnScreen();
  TestAlignedLinesWithScriptsEndAtTheMargin();
  TestDrawnPenFollowsThePaginator();
  TestPreformattedTextDoesNotOpenAScreenWithBlankLines();
  TestAlignedLineCountsItsPictures();
  TestDocxPictureSizes();
  TestDocxTables();
  TestDocxPageBreaks();
  TestDocxNumbering();
  TestDocxRich();
  TestDocxAlignment();
  TestDocxHyphenation();
  TestDocxAroundJustified();
  TestDocxParagraphSpacing();
  TestDocxNothingPastTheEdge();
  TestOdtLayout();
  TestDocxRealDocuments();
  TestFb2NestedNavigation();
  TestOpenErrorMessages();
  TestEpubMetadataOpenCloseRecovery();
  TestSavedPositionPastTheEnd();
  TestClosedBookKeepsItsSavedPlace();
  TestCbzReadPageZoomCloseAndReopen();
  TestCbzZoomFramingSurvivesTransientReset();
  TestDjvuReadPageZoomCloseAndReopen();
  TestCancelledOpenAndRecovery();
  TestPageCacheNamesStayTheSame();
  TestSecondFb2BodyStartsOnTheFirstScreen();
  TestFb2NoteLinks();
  TestFb2LanguageOnFirstOpen();
  TestOpeningKeepsLibraryMetadata();
  TestPreWrapKeepsBlockMargins();
  TestEveryWordIsDrawn();
  TestMobiParseCloseCachedReopenAndRecovery();
  TestKf8Reading();
  TestMobiChapterHeadingPages();
  TestMobi7ChapterInsideMultiPageParagraph();
  TestMobiInlineLinks();
  TestEpubInterruptedSpineAndRecovery();
  TestEpubXmlRecoveryAndZipFailure();
  TestEpubDispatchUsesPreparation();
  TestWarmEpubTocRepair();
  TestDecodeCp1252();
  TestUtf8DetectionAndPassThrough();
  TestDecodeIso88591();
  TestApplyEmbeddedTitleFromMetadata();
  TestUnknownEncodingWithMalformedBytes();
  TestNullAndEmptyInputHandling();
  TestOldPageCacheIsRefused();
  TestFormatListsAgree();
  TestPlainPagesKeepTheParagraphDirection();
  TestPreformattedLinesHaveTheirOwnDirection();
  TestLongPreLineIsBroken();
  TestRuleHasItsOwnRow();
  TestOneScreenLimit();
  TestFirstRowOfAScreenIsDrawnWherePaginated();
  return 0;
}
