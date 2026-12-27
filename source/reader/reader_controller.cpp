#include "app/reader_controller.h"
#include "reader/search_session.h"
#include "reader/image_viewer_session.h"
#include "formats/common/reflow_preparation.h"
#include "reader/glyph_prewarm.h"

#include "app/app.h"
#include "settings/prefs.h"

ReaderController::ReaderController(App &app)
    : cache_preparing_(nullptr), cache_draw_ms_(0), app_(app),
      progress_autosave_book_(nullptr), progress_autosave_dirty_(false),
      last_progress_persist_ms_(0) {
  glyph_prewarm_.reset(new GlyphPrewarm());
}

ReaderController::~ReaderController() {}

void App::OpenImageViewer() { reader_controller_->OpenImageViewer(); }
void App::RunImageViewerFrame(const FrameInput &input) { reader_controller_->RunImageViewerFrame(input); }
void App::InvalidateImageViewer() { reader_controller_->InvalidateImageViewer(); }

void App::OpenSearch() { reader_controller_->OpenSearch(); }
void App::RunSearchFrame(const FrameInput &input) { reader_controller_->RunSearchFrame(input); }
void App::InvalidateSearch(bool forget) { reader_controller_->InvalidateSearch(forget); }

void App::CloseBook() { reader_controller_->CloseBook(); }

void App::CloseBookToReopenLater() {
  Book *book = GetCurrentBook();
  if (!book)
    return;
  CloseBook();
  // After closing: saving its progress on the way out resets what is kept.
  if (prefs)
    prefs->KeepAsLastBook(book);
}

int App::GetBookIndex(Book *book) { return reader_controller_->GetBookIndex(book); }

void App::HandleEventInBook(const FrameInput &input) {
  reader_controller_->HandleEventInBook(input);
}

void App::HandleEventInOpening(const FrameInput &input) {
  reader_controller_->HandleEventInOpening(input);
}

u8 App::OpenBook() { return reader_controller_->OpenBook(); }

void App::ToggleBookmark() { reader_controller_->ToggleBookmark(); }

void App::OnReaderAppletSuspendRequested() {
  reader_controller_->OnAppletSuspendRequested();
}

void App::OnReaderAppletSuspended() { reader_controller_->OnAppletSuspended(); }

void App::OnReaderAppletResumed() { reader_controller_->OnAppletResumed(); }

void App::TickReaderGlyphPrewarm(const FrameInput &input) {
  reader_controller_->TickGlyphPrewarm(input);
}

bool App::PumpReaderPageCache(const FrameInput &input) {
  return reader_controller_->PumpPageCache(input);
}
