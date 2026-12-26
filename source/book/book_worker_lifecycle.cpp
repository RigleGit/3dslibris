#include "book/book.h"

#include "book/page.h"
#include "formats/mupdf/mupdf_worker.h"
#include "shared/debug_log.h"

void Book::ReleaseMuPdfMemoryForSuspend() {
  if (IsPdf() && mupdf_state)
    ReleaseMuPdfMemoryForSuspendImpl(mupdf_state);
}

void Book::ResetFixedLayoutAfterResume() {
  // Called from ReaderController::OnAppletResumed() on the main thread. The
  // rasters and lists are dropped here, never inside the suspend hook.
  ReleaseMuPdfMemoryForSuspend();
  if (IsCbz()) {
    // Old SD handles do not survive HOME; the page reloads from a new one.
    DBG_LOGF(GetStatusReporter(), "[APT][RESUME] CBZ view reset book=%s",
             GetFileName() ? GetFileName() : "");
    ResetCbzTransientViewState();
    DBG_LOGF(GetStatusReporter(), "[APT][RESUME] CBZ view reset done book=%s",
             GetFileName() ? GetFileName() : "");
  }
}
