// Host test for the DjVu wrapper against the real vendored libdjvu.
// Usage: test_djvu_document <fixtures dir> [real book (optional, not committed)]
#include "formats/djvu/djvu_document.h"
#include "test_assert.h"

#include <stdio.h>
#include <string>
#include <vector>

namespace {

std::string g_dir;

std::string Fx(const char *name) { return g_dir + "/" + name; }

void Rgb(uint16_t px, int *r, int *g, int *b) {
  *r = ((px >> 11) & 0x1F) << 3;
  *g = ((px >> 5) & 0x3F) << 2;
  *b = (px & 0x1F) << 3;
}

uint16_t At(const CbzBitmap &bmp, int x, int y) {
  return bmp.pixels[(size_t)y * (size_t)bmp.width + (size_t)x];
}

void ExpectDark(const char *label, uint16_t px) {
  int r, g, b;
  Rgb(px, &r, &g, &b);
  test::ExpectTrue(label, r < 60 && g < 60 && b < 60);
}

void ExpectWhite(const char *label, uint16_t px) {
  int r, g, b;
  Rgb(px, &r, &g, &b);
  test::ExpectTrue(label, r > 220 && g > 220 && b > 220);
}

void TestBitonal() {
  DjvuDocument doc;
  test::ExpectEq("bitonal open", doc.Open(Fx("bitonal.djvu")), DjvuDocument::kOpenOk);
  test::ExpectEq("bitonal pages", doc.PageCount(), 1);
  int w = 0, h = 0;
  test::ExpectTrue("bitonal load", doc.LoadPage(0, &w, &h));
  test::ExpectEq("bitonal width", w, 200);
  test::ExpectEq("bitonal height", h, 300);
  CbzBitmap bmp;
  test::ExpectTrue("bitonal render", doc.RenderLoadedPage(100, 150, &bmp));
  test::ExpectEq("bitonal bmp w", bmp.width, 100);
  test::ExpectEq("bitonal bmp h", bmp.height, 150);
  test::ExpectEq("bitonal pixels", (int)bmp.pixels.size(), 100 * 150);
  // Native block x20..99,y30..129 -> x10..49,y15..64 at half size.
  ExpectDark("block centre", At(bmp, 30, 40));
  ExpectWhite("outside block", At(bmp, 80, 40));
  ExpectWhite("below block", At(bmp, 30, 120));
  // Full size: 300 rows is more than three render bands.
  CbzBitmap tall;
  test::ExpectTrue("bitonal tall render", doc.RenderLoadedPage(200, 300, &tall));
  ExpectDark("tall block", At(tall, 60, 80));
  ExpectWhite("tall outside", At(tall, 150, 80));
  ExpectDark("tall block bottom band", At(tall, 60, 125));
  ExpectWhite("tall below block", At(tall, 60, 200));
  doc.ReleasePage();
}

void TestColor() {
  DjvuDocument doc;
  test::ExpectEq("color open", doc.Open(Fx("color.djvu")), DjvuDocument::kOpenOk);
  int w = 0, h = 0;
  test::ExpectTrue("color load", doc.LoadPage(0, &w, &h));
  test::ExpectEq("color width", w, 150);
  test::ExpectEq("color height", h, 200);
  CbzBitmap bmp;
  test::ExpectTrue("color render", doc.RenderLoadedPage(75, 100, &bmp));
  int r, g, b;
  Rgb(At(bmp, 37, 20), &r, &g, &b);
  test::ExpectTrue("red upper half", r > 150 && g < 90 && b < 90);
  Rgb(At(bmp, 37, 80), &r, &g, &b);
  test::ExpectTrue("blue lower half", b > 150 && r < 90 && g < 90);
}

void TestMultipage() {
  DjvuDocument doc;
  test::ExpectEq("multi open", doc.Open(Fx("multipage.djvu")), DjvuDocument::kOpenOk);
  test::ExpectEq("multi pages", doc.PageCount(), 3);
  int w = 0, h = 0;
  test::ExpectTrue("page 3 load", doc.LoadPage(2, &w, &h));
  test::ExpectEq("page 3 width", w, 200);
  CbzBitmap bmp;
  test::ExpectTrue("page 3 render", doc.RenderLoadedPage(100, 150, &bmp));
  // Page 3 is black except for a white window x60..139,y100..199.
  ExpectDark("page 3 corner", At(bmp, 5, 5));
  ExpectWhite("page 3 window", At(bmp, 50, 75));
  test::ExpectFalse("page out of range", doc.LoadPage(3, &w, &h));
  test::ExpectFalse("negative page", doc.LoadPage(-1, &w, &h));
  // A failed load leaves the document usable.
  test::ExpectTrue("page 2 after failure", doc.LoadPage(1, &w, &h));
  test::ExpectEq("page 2 width", w, 150);
}

void TestDecodeHelper() {
  DjvuDocument doc;
  test::ExpectEq("decode open", doc.Open(Fx("multipage.djvu")), DjvuDocument::kOpenOk);
  CbzDecodedPage page;
  int used = -1;
  test::ExpectTrue("decode ok", DecodeDjvuPage(&doc, 0, 4, 240, 400, &page, &used));
  test::ExpectEq("decode orig w", page.original_width, 200);
  test::ExpectEq("decode orig h", page.original_height, 300);
  int tw = 0, th = 0;
  ComputeCbzDecodeTarget(200, 300, used, 240, 400, &tw, &th);
  test::ExpectEq("decode w follows zoom", page.source_bitmap.width, tw);
  test::ExpectEq("decode h follows zoom", page.source_bitmap.height, th);
  test::ExpectEq("decode used zoom", used, 4);
  // A smaller target must give a smaller bitmap (Old 3DS low zoom).
  CbzDecodedPage small;
  test::ExpectTrue("decode low zoom", DecodeDjvuPage(&doc, 0, 0, 100, 150, &small, &used));
  test::ExpectTrue("low zoom smaller", small.source_bitmap.width < 200);
  test::ExpectFalse("decode bad page", DecodeDjvuPage(&doc, 9, 0, 240, 400, &small, &used));
  test::ExpectEq("no used zoom on failure", used, -1);
}

void TestRejects() {
  DjvuDocument doc;
  test::ExpectEq("indirect", doc.Open(Fx("indirect.djvu")), DjvuDocument::kOpenIndirect);
  test::ExpectFalse("indirect closed", doc.IsOpen());
  test::ExpectEq("garbage", doc.Open(Fx("garbage.djvu")), DjvuDocument::kOpenFailed);
  test::ExpectEq("missing", doc.Open(Fx("does-not-exist.djvu")), DjvuDocument::kOpenFailed);
  test::ExpectTrue("error text kept", doc.LastError()[0] != 0);
  // Not a DjVu file at all.
  test::ExpectEq("text file", doc.Open(g_dir + "/generate_djvu_fixtures.py"), DjvuDocument::kOpenFailed);
  int w, h;
  test::ExpectFalse("load while closed", doc.LoadPage(0, &w, &h));
}

void TestTruncated() {
  DjvuDocument doc;
  const DjvuDocument::OpenResult result = doc.Open(Fx("truncated.djvu"));
  // The directory may be cut off: either the open is refused or the damaged
  // pages fail without crashing and the intact ones still render.
  if (result != DjvuDocument::kOpenOk) {
    test::ExpectEq("truncated refused", result, DjvuDocument::kOpenFailed);
    fprintf(stderr, "truncated: open refused (%s)\n", doc.LastError());
    return;
  }
  int ok_pages = 0;
  int failed_pages = 0;
  for (int i = 0; i < doc.PageCount(); ++i) {
    int w, h;
    CbzBitmap bmp;
    if (doc.LoadPage(i, &w, &h) && doc.RenderLoadedPage(w / 2, h / 2, &bmp))
      ++ok_pages;
    else
      ++failed_pages;
  }
  fprintf(stderr, "truncated: opened, %d pages ok, %d failed\n", ok_pages, failed_pages);
  test::ExpectGt("truncated has a failed page", failed_pages, 0);
}

void TestSuspendReopens() {
  DjvuDocument doc;
  test::ExpectEq("suspend open", doc.Open(Fx("multipage.djvu")), DjvuDocument::kOpenOk);
  doc.Suspend();
  test::ExpectFalse("suspended", doc.IsOpen());
  test::ExpectEq("suspend keeps count", doc.PageCount(), 3);
  int w = 0, h = 0;
  test::ExpectTrue("reload after suspend", doc.LoadPage(1, &w, &h));
  test::ExpectEq("reload width", w, 150);
}

void TestRepeatedOpen() {
  for (int i = 0; i < 40; ++i) {
    DjvuDocument doc;
    test::ExpectEq("loop open", doc.Open(Fx("multipage.djvu")), DjvuDocument::kOpenOk);
    int w, h;
    test::ExpectTrue("loop load", doc.LoadPage(i % 3, &w, &h));
  }
}

bool SamePixels(const CbzDecodedPage &a, const CbzDecodedPage &b) {
  return a.source_bitmap.width == b.source_bitmap.width &&
         a.source_bitmap.height == b.source_bitmap.height &&
         a.source_bitmap.pixels == b.source_bitmap.pixels;
}

// Pages decoded through the warm libdjvu cache must equal a cold decode.
void TestCacheKeepsPagesIdentical() {
  DjvuDocument warm;
  test::ExpectEq("cache open", warm.Open(Fx("multipage.djvu")), DjvuDocument::kOpenOk);
  CbzDecodedPage first[3];
  for (int i = 0; i < 3; ++i)
    test::ExpectTrue("cache first pass", DecodeDjvuPage(&warm, i, 2, 240, 400, &first[i], NULL));
  for (int round = 0; round < 3; ++round) {
    for (int i = 2; i >= 0; --i) {
      CbzDecodedPage again;
      test::ExpectTrue("cache repeat", DecodeDjvuPage(&warm, i, 2, 240, 400, &again, NULL));
      test::ExpectTrue("cache repeat identical", SamePixels(first[i], again));
    }
  }
  warm.Suspend();
  CbzDecodedPage after;
  test::ExpectTrue("cache after suspend", DecodeDjvuPage(&warm, 1, 2, 240, 400, &after, NULL));
  test::ExpectTrue("cache after suspend identical", SamePixels(first[1], after));
}

void TestRealBook(const char *path) {
  DjvuDocument doc;
  const DjvuDocument::OpenResult result = doc.Open(path);
  fprintf(stderr, "real book: open=%d pages=%d\n", (int)result, doc.PageCount());
  test::ExpectEq("real open", result, DjvuDocument::kOpenOk);
  const int samples[] = {0, 1, 2, 100, doc.PageCount() - 1};
  for (int page : samples) {
    CbzDecodedPage decoded;
    int used = -1;
    test::ExpectTrue("real decode",
                     DecodeDjvuPage(&doc, page, 3, 240, 400, &decoded, &used));
    fprintf(stderr, "real page %d: native %dx%d -> %dx%d zoom %d\n", page,
            decoded.original_width, decoded.original_height,
            decoded.source_bitmap.width, decoded.source_bitmap.height, used);
  }
  // Shared dictionaries: sequential pages through the warm cache must equal
  // a cold decode of the same page in a fresh document.
  for (int page = 1; page < 25 && page < doc.PageCount(); ++page) {
    CbzDecodedPage warm_page;
    CbzDecodedPage cold_page;
    DjvuDocument cold;
    test::ExpectEq("real cold open", cold.Open(path), DjvuDocument::kOpenOk);
    test::ExpectTrue("real warm", DecodeDjvuPage(&doc, page, 2, 240, 400, &warm_page, NULL));
    test::ExpectTrue("real cold", DecodeDjvuPage(&cold, page, 2, 240, 400, &cold_page, NULL));
    test::ExpectTrue("real warm == cold", SamePixels(warm_page, cold_page));
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: %s <fixtures dir> [book]\n", argv[0]);
    return 2;
  }
  g_dir = argv[1];
  TestBitonal();
  TestColor();
  TestMultipage();
  TestDecodeHelper();
  TestRejects();
  TestTruncated();
  TestSuspendReopens();
  TestRepeatedOpen();
  TestCacheKeepsPagesIdentical();
  if (argc > 2)
    TestRealBook(argv[2]);
  printf("djvu document tests passed\n");
  return 0;
}
