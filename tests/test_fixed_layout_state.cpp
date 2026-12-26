// Chapter keys, document teardown and overview policy of PDF, XPS, CBZ and
// DJVU books. Book methods are extracted from production over a minimal Book.
#include "formats/common/fixed_layout_viewport_utils.h"
#include "formats/mupdf/mupdf_draw_state.h"
#include "formats/mupdf/mupdf_preview_policy.h"
#include "test_assert.h"

#include <vector>

struct fz_display_list {
  int drops = 0;
};
struct fz_context {};
struct fz_document {};
struct fz_outline {};
static void fz_drop_display_list(fz_context *, fz_display_list *list) {
  if (list)
    ++list->drops;
}
static int contexts_dropped = 0;
static void fz_drop_outline(fz_context *, fz_outline *) {}
static void fz_drop_document(fz_context *, fz_document *) {}
static void fz_drop_context(fz_context *) { ++contexts_dropped; }

struct Chapter {
  unsigned short page;
};
struct Book {
  struct MuPdfState {
    fz_context *ctx = nullptr;
    fz_document *doc = nullptr;
    fz_outline *outline = nullptr;
    fz_display_list *cached_display_list = nullptr;
    fz_display_list *kept_display_list = nullptr;
  };
  bool cbz;
  int position = 0;
  std::vector<Chapter> chapters;
  MuPdfState *mupdf_state = nullptr;
  explicit Book(bool is_cbz) : cbz(is_cbz) {}
  bool IsCbz() const { return cbz; }
  bool IsPdf() const { return !cbz; }
  int GetPosition() const { return position; }
  void SetPosition(int value) { position = value; }
  bool JumpCbzChapter(int delta);
  bool JumpMuPdfChapter(int delta);
  bool Jump(int delta) {
    return cbz ? JumpCbzChapter(delta) : JumpMuPdfChapter(delta);
  }
  void ResetMuPdfState();
};
#include "fixed_layout.inc"

static void TestChapterKeys(bool cbz) {
  Book book(cbz);
  test::ExpectTrue("no chapters, no jump", !book.Jump(1));
  book.chapters = {{0}, {10}, {20}};
  book.position = 3;
  test::ExpectTrue("next chapter", book.Jump(1) && book.position == 10);
  test::ExpectTrue("next chapter again", book.Jump(1) && book.position == 20);
  test::ExpectTrue("nothing after the last", !book.Jump(1) && book.position == 20);
  test::ExpectTrue("previous chapter", book.Jump(-1) && book.position == 10);
  book.position = 14;
  test::ExpectTrue("previous goes to the start of this chapter",
                   book.Jump(-1) && book.position == 10);
  book.position = 0;
  test::ExpectTrue("nothing before the first", !book.Jump(-1));
  test::ExpectTrue("zero does not move", !book.Jump(0));
}

static void TestMuPdfDrawState() {
  MuPdfDrawState draw;
  test::ExpectTrue("a new view owes nothing",
                   !draw.SharpWaitsForIdle() && !draw.OverviewPending() &&
                       !draw.HasGpuFailed() && !draw.HasOverviewFailed(0));
  test::ExpectTrue("nothing to release", !draw.ReleaseSharp());
  draw.ZoomChanged(true);
  test::ExpectTrue("the scaled picture waits", draw.SharpWaitsForIdle());
  test::ExpectTrue("idle releases it once",
                   draw.ReleaseSharp() && !draw.ReleaseSharp());
  test::ExpectTrue("the next draw renders", !draw.SharpWaitsForIdle());
  draw.ZoomChanged(true);
  test::ExpectTrue("zooming again before that draw waits again",
                   draw.SharpWaitsForIdle());
  draw.ZoomChanged(false);
  test::ExpectTrue("an uncovered view renders at once",
                   !draw.SharpWaitsForIdle());
  draw.ZoomChanged(true);
  draw.SharpDone();
  test::ExpectTrue("done", !draw.ReleaseSharp());
  draw.OverviewFailed(3);
  test::ExpectTrue("a failed overview belongs to its page",
                   draw.HasOverviewFailed(3) && !draw.HasOverviewFailed(4));
  draw.GpuFailed();
  draw.ZoomChanged(true);
  test::ExpectTrue("only a new picture gives the GPU another try",
                   draw.HasGpuFailed());
  draw.AllowGpu();
  test::ExpectTrue("the GPU is tried again", !draw.HasGpuFailed());
}

int main() {
  TestMuPdfDrawState();
  TestChapterKeys(false);
  TestChapterKeys(true);

  Book pdf(false);
  fz_context ctx;
  fz_display_list current, kept;
  pdf.mupdf_state = new Book::MuPdfState;
  pdf.mupdf_state->ctx = &ctx;
  pdf.mupdf_state->cached_display_list = &current;
  pdf.mupdf_state->kept_display_list = &kept;
  pdf.ResetMuPdfState();
  test::ExpectEq("current page list released", current.drops, 1);
  test::ExpectEq("previous page list released", kept.drops, 1);
  test::ExpectEq("context released", contexts_dropped, 1);

  using namespace mupdf_preview_policy;
  test::ExpectTrue("a missing overview waits for idle time",
                   Resolve(true, false, false, false) == Defer);
  test::ExpectTrue("a ready overview is used",
                   Resolve(true, true, false, true) == Ensure);
  test::ExpectTrue("a failed overview does not replace the sharp page",
                   Resolve(true, false, true, true) == Skip);
  test::ExpectTrue("with nothing else to show the overview is required",
                   Resolve(true, false, true, false) == Ensure);
  test::ExpectTrue("classic rendering needs the overview",
                   Resolve(false, false, false, false) == Ensure);
  return 0;
}
