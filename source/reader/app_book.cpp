/*
    3dslibris - app_book.cpp
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Summary:
    - Handles open/reopen flow for selected books.
    - Runs parse pipeline by format and switches app mode to reading view.
    - Applies 3DS input mapping and draw/status refresh synchronization.
*/

#include "formats/epub/epub_relayout_memo_utils.h"
#include "app/app.h"
#include "app/reader_controller.h"
#include "reader/search_session.h"
#include "reader/glyph_prewarm.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <expat.h>

#include <3ds.h>

#include "book/book.h"
#include "book/book_parser.h"
#include "book/book_renderer.h"
#include "formats/common/book_error.h"
#include "shared/app_flow_utils.h"
#include "shared/debug_runtime_mode.h"
#include "shared/orientation_utils.h"
#include "shared/text_access_lock.h"
#include "shared/string_utils.h"
#include "reader/book_page_nav.h"
#include "reader/book_switch_utils.h"
#include "reader/deferred_relayout_utils.h"
#include "reader/fixed_layout_reader_input.h"
#include "reader/reader_controls.h"
#include "reader/reflow_reader_input.h"
#include "ui/button.h"
#include "shared/debug_log.h"
#include "book/layout_reflow.h"
#include "formats/common/reflow_preparation.h"
#include "formats/common/reflow_block_cache.h"
#include "reader/search_session.h"
#include "menus/bookmark_menu.h"
#include "menus/chapter_menu.h"
#include "parse.h"
#include "settings/prefs.h"
#include "shared/boot_trace.h"
#include "ui/text.h"

#include "reader/app_book_internal.h"

//! Book-related methods for App class.

// Pull the shared helpers (moved to reader_internal in app_book_internal.cpp)
// into this TU's lookup so existing unqualified call sites still resolve.
using namespace reader_internal;

namespace {
static const u64 kProgressAutosaveIntervalMs = 2ULL * 60ULL * 1000ULL;
} // namespace

void DrawOpeningSplashWithProgress(unsigned done, unsigned total,
                                   void *user_data)
{
  App *app = static_cast<App *>(user_data);
  if (!app)
    return;
  if (!app->IsOpeningPending())
  {
    DrawOpeningSplashImpl(app, done, total);
    return;
  }
  app->SetOpeningSpineProgress(done, total);
  // Runs on the reflow worker between spine items: the only point where the
  // parse hands the shared Text to the UI so the splash progress can redraw.
  text_access::YieldToUi();
}

void ReaderController::ClearDeferredRelayoutState()
{
  app_.SetDeferredRelayoutPending(false);
  app_.SetDeferredRelayoutBook(NULL);
  app_.SetDeferredRelayoutOldPageCount(0);
  app_.SetDeferredRelayoutOldPosition(0);
  app_.MutableDeferredRelayoutOldBookmarks().clear();
  app_.SetDeferredRelayoutInitialPosition(0);
}

void ReaderController::OnAppletSuspendRequested()
{
  // CPU-only viewer buffers have no worker/GPU references. Free them here
  // before aptMainLoop waits in HOME; the session rebuilds on a safe frame.
  SuspendImageViewer();
  if (preparation_) preparation_->SignalPause();
  // Called synchronously from the APT hook: signal only for workers. In-progress reflow
  // and opening state remain owned by their workers across OS suspension.
  Book *bookcurrent_ = app_.GetCurrentBook();
  app_.SetPdfTouchDragActive(false);
  app_.SetPdfTouchLastX(-1);
  app_.SetPdfTouchLastY(-1);
  app_.SetPdfDeferredReadyAtMs(0);
  if (bookcurrent_)
    bookcurrent_->SuspendFixedLayoutWorkers();
}

void ReaderController::OnAppletSuspended()
{
  if (glyph_prewarm_)
    glyph_prewarm_->Reset();
  OnAppletSuspendRequested();
}

void ReaderController::OnAppletResumed()
{
  if (preparation_) preparation_->SignalResume();
  if (search_) search_->dirty = true;
  reflow_input::OnAppletResumed();
  Book *bookcurrent_ = app_.GetCurrentBook();
  if (!bookcurrent_)
    return;
#ifdef DSLIBRIS_DEBUG
  DBG_LOGF(&app_,
           "[APT][RESUME] entry mode=%d is_fixed=%d book=%s",
           (int)app_.GetMode(),
           bookcurrent_->IsFixedLayout() ? 1 : 0,
           bookcurrent_->GetFileName() ? bookcurrent_->GetFileName() : "");
#endif
  // Complete the deferred reflow-worker join from suspend. Non-blocking —
  // if the worker hasn't exited yet, the next StartAsyncReflowOpen call
  // picks it up via its existing non-blocking cleanup branch.
  bookcurrent_->FinishShutdownReflowWorker();
  if (bookcurrent_->IsFixedLayout())
  {
    bookcurrent_->ResumeFixedLayoutWorkers();
    const u32 delay_ms = book_renderer::GetFixedLayoutDeferredDelayMs(bookcurrent_);
    app_.SetPdfDeferredReadyAtMs(delay_ms ? (osGetTime() + delay_ms) : 0);
  }
}

void ReaderController::MarkProgressDirty(Book *book)
{
  if (!book)
    return;
  if (progress_autosave_book_ != book)
  {
    progress_autosave_book_ = book;
    progress_autosave_dirty_ = false;
    last_progress_persist_ms_ = osGetTime();
  }
  progress_autosave_dirty_ = true;
}

void ReaderController::TryPersistProgress(Book *book, bool force)
{
  if (!book || !app_.prefs)
    return;

  if (progress_autosave_book_ != book)
  {
    progress_autosave_book_ = book;
    progress_autosave_dirty_ = false;
    last_progress_persist_ms_ = osGetTime();
  }

  if (!force && !progress_autosave_dirty_)
    return;

  const u64 now_ms = osGetTime();
  if (!force && last_progress_persist_ms_ != 0 &&
      (now_ms - last_progress_persist_ms_) < kProgressAutosaveIntervalMs)
  {
    return;
  }

  app_.PersistPrefs();
  progress_autosave_dirty_ = false;
  last_progress_persist_ms_ = now_ms;
}

void ReaderController::ResetProgressAutosave(Book *book)
{
  progress_autosave_book_ = book;
  progress_autosave_dirty_ = false;
  last_progress_persist_ms_ = osGetTime();
}

bool ReaderController::MaybeFinalizeDeferredRelayout(Book *book, int page_count)
{
  if (!book || !app_.IsDeferredRelayoutPending() ||
      app_.GetDeferredRelayoutBook() != book)
    return false;

  if (deferred_relayout_utils::ShouldCancelFinalDeferredRelayout(
          app_.IsDeferredRelayoutPending(), book->GetPosition(),
          app_.GetDeferredRelayoutInitialPosition()))
  {
    ClearDeferredRelayoutState();
    return false;
  }

  if (!deferred_relayout_utils::ShouldApplyFinalDeferredRelayout(
          app_.IsDeferredRelayoutPending(), false,
          book->GetPosition(), app_.GetDeferredRelayoutInitialPosition()))
  {
    return false;
  }

  book->SetPosition(layout_reflow::RemapPageIndexApprox(
      app_.GetDeferredRelayoutOldPosition(),
      app_.GetDeferredRelayoutOldPageCount(),
      page_count));
  ApplyRemappedBookmarks(
      book, layout_reflow::RemapBookmarksApprox(
                app_.MutableDeferredRelayoutOldBookmarks(),
                app_.GetDeferredRelayoutOldPageCount(), page_count));
  ClearDeferredRelayoutState();
  return true;
}

bool ReaderController::AdvanceCachePreparation(const FrameInput &input) {
  if (!cache_preparing_)
    return false;
  Book *book = cache_preparing_;
  if (input.keys_down & (app_.key.b | app_.key.start)) {
    if (preparation_)
      preparation_->Cancel();
    preparation_.reset();
    cache_preparing_ = nullptr;
    app_.SetCurrentBook(nullptr);
    app_.SetCurrentBookSessionId(0);
    ResetOpeningState(&app_);
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return true;
  }
  if (app_.ShouldAbortWork())
    return true;
  // A fatal preparation error releases its resources but keeps this screen
  // until acknowledgement. It must not fall through to the legacy opener.
  if (!preparation_) {
    if (input.timestamp_ms - cache_draw_ms_ >= 100) {
      DrawOpeningSplashImpl(&app_, 0, 0, cache_label_.c_str());
      cache_draw_ms_ = input.timestamp_ms;
    }
    return true;
  }
  const std::string label = preparation_->Label();
  // Progress text changes slowly: redraw at most every 250 ms. The static top
  // artwork is repainted only when the label changes (and every 2 s in case a
  // resume discarded it).
  if (!cache_draw_ms_ || input.timestamp_ms - cache_draw_ms_ >= 250) {
    const bool label_changed = label != cache_label_;
    if (label_changed)
      DBG_LOGF(&app_, "Reflow preparation stage=%s", label.c_str());
    const bool draw_top = !cache_draw_ms_ || label_changed ||
                          input.timestamp_ms - cache_top_ms_ >= 2000;
    if (draw_top)
      cache_top_ms_ = input.timestamp_ms;
    const u64 splash_begin = osGetTime();
    DrawOpeningSplashImpl(&app_, preparation_->Progress(),
                          preparation_->Total(), label.c_str(), draw_top);
    preparation_->NoteSplash((unsigned)(osGetTime() - splash_begin));
    cache_draw_ms_ = input.timestamp_ms;
    cache_label_ = label;
  }
  const u64 work_begin = osGetTime();
  ReflowPreparation::Result result;
  do {
    result = preparation_->Step();
  } while (result == ReflowPreparation::Pending &&
           osGetTime() - work_begin < preparation_->FrameBudgetMs() &&
           !app_.ShouldAbortWork());
  preparation_->NoteFrame(input.timestamp_ms,
                          (unsigned)(osGetTime() - work_begin));
  if (app_.ShouldAbortWork())
    return true;
  if (result == ReflowPreparation::Pending || result == ReflowPreparation::Paused)
    return true;
  if (result != ReflowPreparation::Complete) {
    if (result != ReflowPreparation::Cancelled) {
      char failure_label[128];
      snprintf(failure_label, sizeof(failure_label), "%s; B: back",
               preparation_->Label());
      preparation_->Cancel();
      preparation_.reset();
      if (app_.GetCurrentBook() == book) {
        app_.SetCurrentBook(nullptr);
        app_.SetCurrentBookSessionId(0);
      }
      cache_label_ = failure_label;
      DBG_LOGF(&app_, "Reflow preparation failed result=%d detail=%s",
               (int)result, cache_label_.c_str());
      DrawOpeningSplashImpl(&app_, 0, 0, cache_label_.c_str());
      cache_draw_ms_ = input.timestamp_ms;
      return true;
    }
    preparation_->Cancel();
    preparation_.reset();
    cache_preparing_ = nullptr;
    app_.SetCurrentBook(nullptr);
    app_.SetCurrentBookSessionId(0);
    ResetOpeningState(&app_);
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return true;
  }
  if (preparation_->PersistenceFailed() && !(input.keys_down & app_.key.a)) {
    if (cache_label_ != preparation_->Label()) {
      cache_label_ = preparation_->Label();
      DrawOpeningSplashImpl(&app_, 0, 0, cache_label_.c_str());
    }
    return true;
  }
  book->SetLayoutRevision(app_.GetLayoutRevision());
  if (app_.IsOpeningNeedsRelayout()) {
    const auto plan = deferred_relayout_utils::BuildOpenRelayoutPlan(
        true, false, app_.GetOpeningOldPageCount(),
        app_.GetOpeningOldPosition(), book->GetPageCount(),
        app_.MutableOpeningOldBookmarks());
    if (plan.has_remap) {
      book->SetPosition(plan.mapped_position);
      ApplyRemappedBookmarks(book, plan.mapped_bookmarks);
      while (book->HasPendingReflowNavigation()) {
        const int rc = book->AdvanceReflowPageCache();
        if (rc > 0)
          return true;
        if (rc < 0) {
          preparation_->Cancel();
          preparation_.reset();
          if (app_.GetCurrentBook() == book) {
            app_.SetCurrentBook(nullptr);
            app_.SetCurrentBookSessionId(0);
          }
          cache_label_ = "Page cache read failed; B: back";
          return true;
        }
      }
    }
  }
  ClearSavedRelayoutState(book);
  app_.SetCurrentBook(book);
  app_.SetCurrentBookSessionId(app_.GetOpeningSessionId());
  preparation_.reset();
  cache_preparing_ = nullptr;
  ResetOpeningState(&app_);
  app_.SetMode(AppMode::Browser);
  OpenBook();
  return true;
}

void ReaderController::HandleEventInOpening(const FrameInput &input)
{
  Prefs *prefs = app_.prefs.get();
  Text *ts = app_.ts.get();
  if (app_.ShouldAbortWork())
    return;
  if (AdvanceCachePreparation(input))
    return;
  MaybeDrawOpeningSplashProgress(&app_);
  const u32 keys = input.keys_down;

  if (keys & (app_.key.b | app_.key.start | app_.key.select))
  {
    Book *cancel_book = app_.GetOpeningBook();
    if (cancel_book)
    {
#ifdef DSLIBRIS_DEBUG
      DBG_LOGF(&app_, "BOOK open cancel: session=%u book=%s",
               app_.GetOpeningSessionId(),
               cancel_book->GetFileName() ? cancel_book->GetFileName() : "");
#endif
      cancel_book->RequestAbortOpen();
      cancel_book->CancelAsyncReflowOpen();
    }
    app_.SetOpeningPending(false);
    app_.SetOpeningBook(NULL);
    app_.SetOpeningSessionId(0);
    app_.SetOpeningNeedsRelayout(false);
    app_.SetOpeningOldPageCount(0);
    app_.SetOpeningOldPosition(0);
    app_.MutableOpeningOldBookmarks().clear();
    app_.SetOpeningStartedAtMs(0);
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return;
  }

  if (!app_.IsOpeningPending() || !app_.GetOpeningBook())
  {
    ResetOpeningState(&app_);
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return;
  }

  Book *opening_book = app_.GetOpeningBook();
  const unsigned int opening_session_id = app_.GetOpeningSessionId();
  if (!opening_book->PumpAsyncReflowOpen())
    return;

  boot_trace::Boot("async open complete begin");
  const u8 err = opening_book->ConsumeAsyncReflowOpenResult();
#ifdef DSLIBRIS_DEBUG
  {
    const u64 elapsed_ms =
        app_.GetOpeningStartedAtMs() ? (osGetTime() - app_.GetOpeningStartedAtMs()) : 0;
    DBG_LOGF(&app_,
             "REFLOW: async open complete session=%u rc=%u ms=%llu book=%s",
             app_.GetOpeningSessionId(), (unsigned)err,
             (unsigned long long)elapsed_ms,
             opening_book->GetFileName() ? opening_book->GetFileName() : "");
  }
#endif

  OpenBookRelayoutState relayout_state = {
      app_.IsOpeningNeedsRelayout(), app_.GetOpeningOldPageCount(),
      app_.GetOpeningOldPosition(), app_.MutableOpeningOldBookmarks()};

  ResetOpeningState(&app_);

  if (err)
  {
    boot_trace::Boot("async open failed");
    CloseFailedOpenBook(&app_, opening_book, opening_session_id,
                        err == BOOK_ERR_CANCELLED ? "cancelled"
                                                  : "async-open-failed");
    app_.SetCurrentBook(nullptr);
    app_.SetCurrentBookSessionId(0);
    app_.SetPdfDeferredReadyAtMs(0);
    ClearDeferredRelayoutState();
    if (err == BOOK_ERR_CANCELLED)
    {
      app_.SetMode(AppMode::Browser);
      app_.SetBrowserDirty(true);
      return;
    }
    if (const char *desc = DescribeBookOpenError(err))
    {
      app_.PrintStatus(desc);
    }
    else
    {
      char msg[64];
      snprintf(msg, sizeof(msg), "error (%d)", err);
      app_.PrintStatus(msg);
    }
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return;
  }

  const int pageCount = opening_book->GetPageCount();
  if (!ShouldAttachOpeningResult(opening_session_id,
                                 opening_book->GetOpenSessionId(),
                                 opening_book->IsOpenAbortRequested(),
                                 pageCount))
  {
    boot_trace::Boot("async open attach denied");
    const char *cause = DescribeOpeningFailureCause(
        opening_session_id, opening_book->GetOpenSessionId(),
        opening_book->IsOpenAbortRequested(), pageCount);
    DBG_LOGF(&app_,
             "BOOK attach denied: cause=%s session=%u book_session=%u pages=%d book=%s",
             cause, opening_session_id, opening_book->GetOpenSessionId(),
             pageCount, SafeBookName(opening_book));
    if (strcmp(cause, "aborted") != 0)
      app_.PrintStatus("error: book has no parsed pages");
    CloseFailedOpenBook(&app_, opening_book, opening_session_id, cause);
    app_.SetCurrentBook(nullptr);
    app_.SetCurrentBookSessionId(0);
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return;
  }

  app_.SetCurrentBook(opening_book);
  app_.SetCurrentBookSessionId(opening_session_id);
  Book *bookcurrent_ = app_.GetCurrentBook();
  bookcurrent_->SetLayoutRevision(app_.GetLayoutRevision());
  DBG_LOGF(&app_, "BOOK open attach session=%u book=%s", opening_session_id,
           SafeBookName(bookcurrent_));
  DBG_LOGF(&app_, "Generated %d pages", pageCount);

  deferred_relayout_utils::OpenRelayoutPlan open_plan =
      deferred_relayout_utils::BuildOpenRelayoutPlan(
          relayout_state.needs_relayout, false,
          relayout_state.old_page_count, relayout_state.old_position, pageCount,
          relayout_state.old_bookmarks);
  if (open_plan.has_remap)
  {
    bookcurrent_->SetPosition(open_plan.mapped_position);
    ApplyRemappedBookmarks(bookcurrent_, open_plan.mapped_bookmarks);
  }
  if (open_plan.defer_final_remap)
  {
    app_.SetDeferredRelayoutPending(true);
    app_.SetDeferredRelayoutBook(bookcurrent_);
    app_.SetDeferredRelayoutOldPageCount(relayout_state.old_page_count);
    app_.SetDeferredRelayoutOldPosition(relayout_state.old_position);
    app_.MutableDeferredRelayoutOldBookmarks() = relayout_state.old_bookmarks;
    app_.SetDeferredRelayoutInitialPosition(open_plan.mapped_position);
  }
  else
  {
    ClearDeferredRelayoutState();
  }
  if (bookcurrent_->HasPendingMobiPageCacheSave())
  {
    boot_trace::Boot("async open cache save begin");
    DrawOpeningSplashImpl(&app_, 0, 0, "saving cache...");
#ifdef DSLIBRIS_DEBUG
    u64 t0_flush = osGetTime();
#endif
    bookcurrent_->FlushPendingCacheSaves();
    boot_trace::Boot("async open cache save done");
#ifdef DSLIBRIS_DEBUG
    DBG_LOGF(&app_, "FlushPendingCacheSaves (open): ms=%u", (unsigned)(osGetTime() - t0_flush));
#endif
  }

  app_.ShowCurrentBookView();
  boot_trace::Boot("async open show book view");
  DBG_LOG(&app_, "OpenBook: switched mode to APP_MODE_BOOK");

  bookcurrent_->SetLastOpenedTime((uint32_t)time(NULL));
  DBG_LOGF(&app_, "recently-opened: recording t=%lu for \"%s\"",
           (unsigned long)bookcurrent_->GetLastOpenedTime(),
           bookcurrent_->GetFileName() ? bookcurrent_->GetFileName() : "?");
  if (bookcurrent_->GetPosition() >= pageCount)
    bookcurrent_->SetPosition(0);
  book_nav::DrawPage(bookcurrent_, ts);
  boot_trace::Boot("async open first page drawn");
  if (bookcurrent_ && bookcurrent_->IsFixedLayout())
    app_.SetPdfDeferredReadyAtMs(
        book_renderer::HasPendingFixedLayoutDeferredWork(bookcurrent_)
            ? (osGetTime() + book_renderer::GetFixedLayoutDeferredDelayMs(bookcurrent_))
            : 0);
  app_.RequestStatusRedraw();
  app_.SetPrefsLayoutNoticePending(false);
  prefs->Write();
  ResetProgressAutosave(bookcurrent_);
  boot_trace::Boot("async open done");
}

void ReaderController::ReportPageCacheError() {
  if (search_)
    search_->engine.Cancel();
  cache_page_error_ = true;
  Book *book = app_.GetCurrentBook();
  const bool oom =
      book && book->GetReflowPageCacheResult() == reflow_block_cache::NoMemory;
  DrawOpeningSplashImpl(&app_, 0, 0,
                        oom ? "not enough cache memory; B: back"
                            : "cache read failed; A: rebuild B: back");
}

void ReaderController::TickGlyphPrewarm(const FrameInput &input) {
  Book *book = app_.GetCurrentBook();
  if (!glyph_prewarm_)
    return;
  if (app_.GetMode() != AppMode::Book || !book || app_.IsAppletSuspended() ||
      !aptIsActive()) {
    glyph_prewarm_->Reset();
    return;
  }
  const bool active =
      input.keys_down != 0 || input.keys_held != 0 || input.touch_active;
  const bool blocked =
      app_.ShouldAbortWork() || cache_page_error_ || cache_page_loading_ ||
      book->HasPendingReflowPageRead() || book->HasPendingReflowNavigation() ||
      book->IsAsyncReflowOpenPending() || app_.ts->HasDirtyScreens();
  glyph_prewarm_->Tick(&app_, book, app_.ts.get(), input.timestamp_ms, active,
                       blocked);
}

bool ReaderController::PumpPageCache(const FrameInput &input) {
  Book *book = app_.GetCurrentBook();
  const AppMode mode = app_.GetMode();
  if (!book || !book->HasReflowPageCache() ||
      (mode != AppMode::Book && mode != AppMode::Search &&
       mode != AppMode::Bookmarks && mode != AppMode::Chapters))
    return false;
  if (app_.ShouldAbortWork())
    return true;
  if (cache_page_error_) {
    if (input.keys_down & (app_.key.b | app_.key.start)) {
      cache_page_error_ = false;
      book->CancelReflowPageRequest();
      app_.ShowLibraryView();
      return true;
    }
    if ((input.keys_down & app_.key.a) &&
        book->GetReflowPageCacheResult() != reflow_block_cache::NoMemory) {
      cache_page_error_ = false;
      book->InvalidateReflowPageCacheFile();
      const int position = book->GetPosition();
      CloseBook(false);
      book->SetPosition(position);
      app_.SetMode(AppMode::Browser);
      OpenBook();
      return true;
    }
    return true;
  }
  const auto cache_result = book->GetReflowPageCacheResult();
  if (cache_result == reflow_block_cache::NoMemory ||
      cache_result == reflow_block_cache::IoError ||
      cache_result == reflow_block_cache::Corrupt) {
    ReportPageCacheError();
    return true;
  }
  if (!book->HasPendingReflowPageRead()) {
    cache_page_started_ms_ = 0;
    return false;
  }
  // The search owns its CPU/I/O budget and can resume after each requested
  // block.
  if (mode == AppMode::Search && !book->HasPendingReflowNavigation())
    return false;
  if (!cache_page_started_ms_)
    cache_page_started_ms_ = input.timestamp_ms;
  if (mode == AppMode::Book &&
      (input.keys_down & (app_.key.b | app_.key.start))) {
    book->CancelReflowPageRequest();
    cache_page_loading_ = false;
    cache_page_started_ms_ = 0;
    if (input.keys_down & app_.key.start)
      app_.ShowLibraryView();
    else {
      book_nav::DrawPage(book, app_.ts.get());
      app_.RequestStatusRedraw();
    }
    return true;
  }
  if (mode != AppMode::Book && input.keys_down)
    return false; // Deliver cancellation/navigation before data I/O.
  const int before = book->GetPosition();
  const u64 work_begin = osGetTime();
  int result;
  do {
    result = book->AdvanceReflowPageCache();
  } while (result > 0 && osGetTime() - work_begin < 30 &&
           !app_.ShouldAbortWork());
  if (app_.ShouldAbortWork())
    return true;
  if (result < 0) {
    ReportPageCacheError();
    return true;
  }
  if (result > 0) {
    if (mode == AppMode::Book && !cache_page_loading_ &&
        input.timestamp_ms - cache_page_started_ms_ >= 150) {
      app_.ts->SetScreen(app_.ts->screenright);
      const int style = app_.ts->GetStyle();
      app_.ts->SetStyle(TEXT_STYLE_BROWSER);
      app_.ts->SetPen(5, app_.ts->LogicalHeight() - 6);
      app_.ts->PrintString("loading page...");
      app_.ts->SetStyle(style);
      app_.ts->MarkScreenDirty(app_.ts->screenright);
      cache_page_loading_ = true;
    }
    return mode == AppMode::Book;
  }
  if (mode == AppMode::Bookmarks)
    app_.bookmarkmenu->dirty = true;
  if (mode == AppMode::Chapters)
    app_.chaptermenu->dirty = true;
  if (mode == AppMode::Search && search_)
    search_->dirty = true;
  if (mode == AppMode::Book &&
      (before != book->GetPosition() || cache_page_loading_)) {
    book_nav::DrawPage(book, app_.ts.get());
    app_.RequestStatusRedraw();
    if (before != book->GetPosition())
      MarkProgressDirty(book);
  }
  cache_page_loading_ = false;
  cache_page_started_ms_ = 0;
  return false;
}

void ReaderController::HandleEventInBook(const FrameInput &input)
{
  Book *bookcurrent_ = app_.GetCurrentBook();
  Text *ts = app_.ts.get();
  if (app_.ShouldAbortWork() || !bookcurrent_)
    return;

  const bool landscape =
      orientation_utils::IsLandscape(bookcurrent_->GetOrientation());
  const ReaderControls ctrl = BuildReaderControls(
      SelectedControlScheme(app_.prefs.get(), landscape), landscape, app_.key);
#ifdef DSLIBRIS_DEBUG
  {
    static bool scheme_checked = false;
    const char *why = 0;
    if (!scheme_checked) {
      scheme_checked = true;
      for (int s = 0; s < (int)CONTROL_SCHEME_COUNT; ++s)
        for (int l = 0; l < 2; ++l)
          if (!ValidateScheme(BuildReaderControls((ControlScheme)s, l != 0, app_.key), &why))
            DBG_LOGF(&app_, "Control scheme %d landscape=%d invalid: %s", s, l, why);
    }
  }
#endif
  const u16 position_before = bookcurrent_->GetPosition();
  u16 pagecurrent = bookcurrent_->GetPosition();
  u16 pagecount = bookcurrent_->GetPageCount();

  if (bookcurrent_->IsFixedLayout()) {
    if (fixed_layout_input::HandleInBook(app_, bookcurrent_, ts, input,
                                         &pagecurrent, pagecount, ctrl))
      app_.RequestStatusRedraw();
    if (bookcurrent_->GetPosition() != position_before) {
#ifdef DSLIBRIS_DEBUG
      DBG_LOGF(&app_,
               "PROGRESS pos changed (fixed) book=%s from=%u to=%u pagecount=%u",
               SafeBookName(bookcurrent_), (unsigned)position_before,
               (unsigned)bookcurrent_->GetPosition(), (unsigned)pagecount);
#endif
      MarkProgressDirty(bookcurrent_);
    }
    TryPersistProgress(bookcurrent_, false);
    return;
  }

  bool status_dirty = reflow_input::HandleInBook(
      app_, bookcurrent_, ts, app_.prefs.get(), input,
      &pagecurrent, &pagecount, ctrl);
  if (app_.GetMode() == AppMode::ImageViewer) return;
  if (MaybeFinalizeDeferredRelayout(bookcurrent_, (int)pagecount)) {
    book_nav::DrawPage(bookcurrent_, ts);
    status_dirty = true;
    MarkProgressDirty(bookcurrent_);
  }
  if (bookcurrent_->GetPosition() != position_before) {
#ifdef DSLIBRIS_DEBUG
    DBG_LOGF(&app_,
             "PROGRESS pos changed (reflow) book=%s from=%u to=%u pagecount=%u",
             SafeBookName(bookcurrent_), (unsigned)position_before,
             (unsigned)bookcurrent_->GetPosition(), (unsigned)pagecount);
#endif
    MarkProgressDirty(bookcurrent_);
  }
  TryPersistProgress(bookcurrent_, false);
  if (status_dirty)
    app_.RequestStatusRedraw();
}

void ReaderController::ToggleBookmark()
{
  Book *bookcurrent_ = app_.GetCurrentBook();
  Text *ts = app_.ts.get();

  if (!bookcurrent_ || !bookcurrent_->SupportsBookmarks())
    return;
  // Toggle bookmark for the current page.
  std::list<u16> &bookmarks = bookcurrent_->GetBookmarks();
  u16 pagecurrent = bookcurrent_->GetPosition();

  bool found = false;
  for (std::list<u16>::iterator i = bookmarks.begin(); i != bookmarks.end();
       i++)
  {
    if (*i == pagecurrent)
    {
      bookmarks.erase(i);
      found = true;
      break;
    }
  }

  if (!found)
  {
    auto it = std::lower_bound(bookmarks.begin(), bookmarks.end(), pagecurrent);
    bookmarks.insert(it, pagecurrent);
  }

  MarkProgressDirty(bookcurrent_);
  TryPersistProgress(bookcurrent_, false);

  book_nav::DrawPage(bookcurrent_, ts);
  const u32 delay_ms =
      bookcurrent_ ? book_renderer::GetFixedLayoutDeferredDelayMs(bookcurrent_) : 0;
  app_.SetPdfDeferredReadyAtMs(delay_ms ? (osGetTime() + delay_ms) : 0);
  app_.RequestStatusRedraw();
}

void ReaderController::CloseBook(bool persist_progress)
{
  cache_page_error_ = cache_page_loading_ = false;
  cache_page_started_ms_ = 0;
  if (preparation_) {
    preparation_->Cancel();
    preparation_.reset();
  }
  // Back to the library: nothing is kept for a later relayout.
  epub_relayout_memo::Clear();
  cache_preparing_ = nullptr;
  InvalidateImageViewer();
  InvalidateSearch(true);
  Book *bookcurrent_ = app_.GetCurrentBook();
  app_.SetInlineLinkFocusActive(false);
  app_.SetInlineLinkHoldArmed(false);
  app_.SetInlineLinkHoldConsumed(false);
  app_.SetInlineLinkHoldStartedAtMs(0);

  if (bookcurrent_)
  {
    if (persist_progress)
      TryPersistProgress(bookcurrent_, true);
    DBG_LOGF(&app_, "BOOK close current session=%u book=%s",
             app_.GetCurrentBookSessionId(), SafeBookName(bookcurrent_));
    bookcurrent_->Close();
    app_.SetCurrentBook(NULL);
    app_.SetCurrentBookSessionId(0);
  }
  ResetProgressAutosave(nullptr);
  app_.SetPdfDeferredReadyAtMs(0);
  ResetOpeningState(&app_);
  ClearDeferredRelayoutState();
}

int ReaderController::GetBookIndex(Book *b)
{
  std::vector<Book *> &books = app_.books;

  if (!b)
    return -1;
  std::vector<Book *>::iterator it;
  int i = 0;
  for (it = books.begin(); it < books.end(); it++, i++)
  {
    if (*it == b)
      return i;
  }
  return -1;
}

// NOTE: ReaderController::OpenBook moved to app_book_open.cpp.

void App::parse_error(XML_Parser p)
{
  char msg[128];
  snprintf(msg, sizeof(msg), "%d:%d: %s\n",
           (int)XML_GetCurrentLineNumber(p),
           (int)XML_GetCurrentColumnNumber(p),
           XML_ErrorString(XML_GetErrorCode(p)));
  PrintStatus(msg);
}
