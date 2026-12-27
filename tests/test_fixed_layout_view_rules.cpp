// The view operations of PDF/XPS and comics, extracted from production over a
// minimal Book: the same input must leave both in the same place.
#include "formats/common/fixed_layout_overview.h"
#include "formats/common/fixed_layout_preview_constants.h"
#include "formats/common/fixed_layout_screen_constants.h"
#include "formats/common/fixed_layout_viewport_utils.h"
#include "formats/common/pdf_view_utils.h"
#include "test_assert.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

struct MuPdfNavigationBounds {
  float left = 0, top = 0, width = 1, height = 1;
};
struct Prefs {
  bool fixed_layout_rtl = false;
};
struct PreviewCache {
  int page = -1, bitmap_width = 0, bitmap_height = 0;
  float left = 0, top = 0, width = 1, height = 1;
};
static bool BitmapCacheValid(const PreviewCache &, int) { return false; }
namespace app_flow_utils {
enum class MuPdfDocumentKind { Pdf };
}
static float ComputeEffectiveMuPdfZoom(app_flow_utils::MuPdfDocumentKind, int z) {
  return pdf_view_utils::ZoomForIndex(z);
}
static const int kPdfPreviewPadding = fixed_layout_preview::kPadding;

struct Book {
  struct State {
    float page_width = 600, page_height = 900;
    int target_top_width = 240, target_top_height = 400;
    int target_bottom_width = 240, target_bottom_height = 320;
    bool is_new_3ds = false;
    fixed_layout_viewport_utils::ViewportState viewport;
  };
  struct MuPdfState : State {
    app_flow_utils::MuPdfDocumentKind document_kind =
        app_flow_utils::MuPdfDocumentKind::Pdf;
    PreviewCache current_preview;
  };
  struct CbzState : State {};

  MuPdfState pdf;
  CbzState comic;
  MuPdfState *mupdf_state = &pdf;
  CbzState *cbz_state = &comic;
  Prefs prefs;
  int cache_updates = 0;
  Prefs *GetPrefs() { return &prefs; }
  bool IsPdf() const { return true; }
  bool IsCbz() const { return true; }

  bool ChangeMuPdfZoom(int delta);
  bool MoveMuPdfViewportToPreview(int x, int y);
  bool TranslateMuPdfViewport(float dx, float dy);
  void SetMuPdfViewportInteraction(bool active);
  void ResetMuPdfViewport();
  bool ChangeCbzZoom(int delta);
  bool MoveCbzViewportToPreview(int x, int y);
  bool TranslateCbzViewport(float dx, float dy);
  void SetCbzViewportInteraction(bool active);
  void ResetCbzViewport();
};

static Book *current_book;
static void UpdateMuPdfCachesForZoom(Book::MuPdfState *) {
  ++current_book->cache_updates;
}
#include "view_rules.inc"

static void ExpectSame(const Book &book) {
  const auto &a = book.pdf.viewport;
  const auto &b = book.comic.viewport;
  test::ExpectEq("same zoom", a.zoom_index, b.zoom_index);
  test::ExpectTrue("same centre",
                   a.center_x == b.center_x && a.center_y == b.center_y);
  test::ExpectTrue("same interaction",
                   a.interaction_active == b.interaction_active);
}

static void ExpectCentre(const Book &book, float x, float y) {
  ExpectSame(book);
  test::ExpectTrue("centre", std::abs(book.pdf.viewport.center_x - x) < 0.0001f &&
                                 std::abs(book.pdf.viewport.center_y - y) < 0.0001f);
}

static void TestZoomSteps() {
  Book book;
  current_book = &book;
  book.pdf.viewport.max_zoom_index = book.comic.viewport.max_zoom_index = 6;
  test::ExpectTrue("no step", !book.ChangeMuPdfZoom(0) && !book.ChangeCbzZoom(0));
  test::ExpectTrue("page fit is the lowest zoom",
                   !book.ChangeMuPdfZoom(-1) && !book.ChangeCbzZoom(-1));
  for (int i = 3; i <= 6; ++i) {
    test::ExpectTrue("zoom in", book.ChangeMuPdfZoom(1) && book.ChangeCbzZoom(1));
    test::ExpectEq("one step", book.pdf.viewport.zoom_index, i);
    ExpectSame(book);
  }
  test::ExpectTrue("highest zoom",
                   !book.ChangeMuPdfZoom(1) && !book.ChangeCbzZoom(1));
  test::ExpectEq("only real changes touch the PDF rasters", book.cache_updates, 4);
  book.pdf.viewport.max_zoom_index = book.comic.viewport.max_zoom_index = 3;
  test::ExpectTrue("the state limit wins",
                   book.ChangeMuPdfZoom(-1) && book.ChangeCbzZoom(-1));
  test::ExpectEq("limited", book.pdf.viewport.zoom_index, 3);
  ExpectSame(book);
}

static void TestPanResetAndTouch() {
  Book book;
  current_book = &book;
  test::ExpectTrue("tiny pan ignored",
                   !book.TranslateMuPdfViewport(0.0004f, -0.0004f) &&
                       !book.TranslateCbzViewport(0.0004f, -0.0004f));
  ExpectCentre(book, 0.5f, 0.5f);
  test::ExpectTrue("pan", book.TranslateMuPdfViewport(2, -0.25f) &&
                              book.TranslateCbzViewport(2, -0.25f));
  ExpectCentre(book, 1.0f, 0.25f);
  test::ExpectTrue("pan at the edge is idle",
                   !book.TranslateMuPdfViewport(1, 0) &&
                       !book.TranslateCbzViewport(1, 0));

  book.pdf.viewport.zoom_index = book.comic.viewport.zoom_index = 5;
  book.SetMuPdfViewportInteraction(true);
  book.SetCbzViewportInteraction(true);
  ExpectSame(book);
  book.ResetMuPdfViewport();
  book.ResetCbzViewport();
  ExpectCentre(book, 0, 0);
  test::ExpectTrue("page turn ends the gesture and keeps the zoom",
                   !book.pdf.viewport.interaction_active &&
                       book.pdf.viewport.zoom_index == 5);
  book.prefs.fixed_layout_rtl = true;
  book.ResetMuPdfViewport();
  book.ResetCbzViewport();
  ExpectCentre(book, 1, 0);

  // Overview panel of a 600x900 page: (13,4) 213x320 at most.
  test::ExpectTrue("touch moves", book.MoveMuPdfViewportToPreview(0, 0) &&
                                      book.MoveCbzViewportToPreview(0, 0));
  ExpectSame(book);
  const auto corner = book.pdf.viewport;
  test::ExpectTrue("clamped to keep the view inside the page",
                   corner.center_x > 0.05f && corner.center_x < 0.3f &&
                       corner.center_y > 0.05f && corner.center_y < 0.3f);
  test::ExpectTrue("same touch is idle",
                   !book.MoveMuPdfViewportToPreview(0, 0) &&
                       !book.MoveCbzViewportToPreview(0, 0));
}

static void TestRandomSequences() {
  std::srand(7);
  int moved = 0;
  for (int run = 0; run < 2000; ++run) {
    Book book;
    current_book = &book;
    const float w = 100.0f + std::rand() % 2000, h = 100.0f + std::rand() % 2000;
    const bool landscape = std::rand() % 2;
    for (Book::State *s : {static_cast<Book::State *>(&book.pdf),
                           static_cast<Book::State *>(&book.comic)}) {
      s->page_width = w;
      s->page_height = h;
      s->viewport.max_zoom_index = 6;
      s->target_top_width = landscape ? 400 : 240;
      s->target_top_height = landscape ? 240 : 400;
      s->target_bottom_width = landscape ? 320 : 240;
      s->target_bottom_height = landscape ? 240 : 320;
    }
    book.prefs.fixed_layout_rtl = std::rand() % 2;
    for (int op = 0; op < 20; ++op) {
      bool a = false, b = false;
      switch (std::rand() % 4) {
      case 0: {
        const int d = std::rand() % 5 - 2;
        a = book.ChangeMuPdfZoom(d);
        b = book.ChangeCbzZoom(d);
        break;
      }
      case 1: {
        const float dx = (std::rand() % 201 - 100) / 250.0f;
        const float dy = (std::rand() % 201 - 100) / 250.0f;
        a = book.TranslateMuPdfViewport(dx, dy);
        b = book.TranslateCbzViewport(dx, dy);
        break;
      }
      case 2: {
        const int x = std::rand() % 340 - 10, y = std::rand() % 340 - 10;
        a = book.MoveMuPdfViewportToPreview(x, y);
        b = book.MoveCbzViewportToPreview(x, y);
        break;
      }
      default:
        book.ResetMuPdfViewport();
        book.ResetCbzViewport();
        break;
      }
      test::ExpectTrue("same answer", a == b);
      ExpectSame(book);
      moved += a;
    }
  }
  test::ExpectTrue("the sequences did move", moved > 5000);
}

static void TestSharedHelpers() {
  using namespace fixed_layout_viewport_utils;
  test::ExpectEq("no pages", ClampPageIndex(3, 0), 0);
  test::ExpectEq("before the first", ClampPageIndex(-1, 5), 0);
  test::ExpectEq("past the last", ClampPageIndex(9, 5), 4);
  test::ExpectEq("inside", ClampPageIndex(2, 5), 2);

  int tw = 240, th = 400, bw = 240, bh = 320;
  test::ExpectTrue("same orientation",
                   !SyncTargetDims(orientation_utils::ORIENT_TURNED_LEFT, &tw,
                                   &th, &bw, &bh) &&
                       !SyncTargetDims(orientation_utils::ORIENT_TURNED_RIGHT,
                                       &tw, &th, &bw, &bh));
  test::ExpectTrue("landscape",
                   SyncTargetDims(orientation_utils::ORIENT_LANDSCAPE, &tw, &th,
                                  &bw, &bh) &&
                       tw == 400 && th == 240 && bw == 320 && bh == 240);

  const pdf_view_utils::PreviewLayout overview = {10, 20, 200, 300};
  const auto part = OverviewMarker(overview, {0.25f, 0.5f, 0.5f, 0.25f});
  test::ExpectTrue("marker", part.x == 60 && part.y == 170 &&
                                 part.width == 100 && part.height == 75);
  const auto whole = OverviewMarker(overview, {0, 0, 1, 1});
  test::ExpectTrue("whole page", whole.x == 10 && whole.y == 20 &&
                                     whole.width == 200 && whole.height == 300);
}

int main() {
  TestSharedHelpers();
  TestZoomSteps();
  TestPanResetAndTouch();
  TestRandomSequences();
  puts("PASS: PDF and comic view rules agree");
}
