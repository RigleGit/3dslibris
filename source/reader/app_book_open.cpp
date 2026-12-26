/*
    3dslibris - app_book_open.cpp
    Extracted from app_book.cpp. Holds ReaderController::OpenBook, the
    central open/reopen pipeline: fast-path reuse, async reflow path,
    synchronous parse path, deferred-relayout bookkeeping, and final
    mode switch to the reader view.

    Shared helpers (SafeBookName, ReuseParsedBook, CaptureRelayoutState,
    DrawOpeningSplash*, ResetOpeningState, DetachCurrentBookForSwitch,
    OpenSelectedBook, CloseFailedOpenBook, EnsureBookMode,
    ResetBookRenderState, ApplyRemappedBookmarks, and the
    OpenBookRelayoutState struct) live in app_book_internal.{h,cpp}.

    No behavior change — pure code motion.
*/

#include "app/app.h"
#include "app/reader_controller.h"

#include <stdio.h>
#include <time.h>
#include <new>

#include <3ds.h>

#include "book/book.h"
#include "shared/string_utils.h"
#include "formats/common/reflow_preparation.h"
#include "book/book_renderer.h"
#include "formats/common/book_error.h"
#include "shared/sd_space_monitor.h"
#include "reader/app_book_internal.h"
#include "reader/book_page_nav.h"
#include "reader/deferred_relayout_utils.h"
#include "settings/prefs.h"
#include "shared/boot_trace.h"
#include "shared/debug_log.h"
#include "shared/debug_runtime_mode.h"
#include "ui/text.h"
#include "ui/text_limits.h"
#include "shared/book_ext_utils.h"

using namespace reader_internal;

namespace {

static int ClampLineSpacingSetting(int value) {
  if (value < 0)
    return 0;
  if (value > 16)
    return 16;
  return value;
}

static void ApplyEffectiveTextLayoutSettings(App *app, Book *book) {
  if (!app || !app->ts)
    return;
  int font_size = app->reader_layout.font_size;
  int line_spacing = app->reader_layout.line_spacing;
  if (book && book->UsesTextLayoutSettings()) {
    if (book->GetStyleFontSizeOverride() >= 0)
      font_size = book->GetStyleFontSizeOverride();
    if (book->GetStyleLineSpacingOverride() >= 0)
      line_spacing = book->GetStyleLineSpacingOverride();
  }
  app->ts->SetPixelSize((u8)ClampTextPixelSize(font_size));
  app->ts->linespacing = ClampLineSpacingSetting(line_spacing);
}

} // namespace

u8 ReaderController::OpenBook()
{
  sd_space_monitor::Dismiss();
  boot_trace::Boot("open book begin");
  Prefs *prefs = app_.prefs.get();
  Text *ts = app_.ts.get();
  Book *selected_book = app_.GetSelectedBook();
  Book *bookcurrent_ = app_.GetCurrentBook();
  InvalidateImageViewer();
  InvalidateSearch(selected_book != bookcurrent_);

  if (app_.ShouldAbortWork()) {
    boot_trace::Boot("open book aborted before start");
    return BOOK_ERR_CANCELLED;
  }

  //! Attempt to open book indicated by bookselected.

  if (!selected_book || selected_book->IsBrowserFolder()) {
    boot_trace::Boot("open book invalid selection");
    return 254;
  }

  LeaveSettingsBeforeOpen(&app_);

  ApplyEffectiveTextLayoutSettings(&app_, selected_book);

  const bool use_async_reflow =
      !debug_runtime::BackgroundWorkersDisabled() &&
      selected_book->SupportsAsyncReflowOpen();
  const bool needs_relayout = app_.BookNeedsRelayout(selected_book);
  const bool switching_books =
      (bookcurrent_ && bookcurrent_ != selected_book);
  const unsigned int session_id =
      switching_books ? app_.AllocateBookSessionId()
                      : (app_.GetCurrentBookSessionId()
                             ? app_.GetCurrentBookSessionId()
                             : app_.AllocateBookSessionId());
  DBG_LOGF(&app_,
           "BOOK switch: request session=%u current_session=%u current=%s selected=%s needs_relayout=%u async=%u",
           session_id, app_.GetCurrentBookSessionId(), SafeBookName(bookcurrent_),
           SafeBookName(selected_book), needs_relayout ? 1u : 0u,
           use_async_reflow ? 1u : 0u);

  // Switching books closes the previous one in DetachCurrentBookForSwitch().
  // Persist first so Close() cannot reset/write it back as page 1.
  if (progress_autosave_dirty_ && progress_autosave_book_ &&
      progress_autosave_book_ != selected_book)
    TryPersistProgress(progress_autosave_book_, true);
  if (switching_books) {
    TryPersistProgress(bookcurrent_, true);
  }

  // Fast path: selected book is already parsed and resident.
  if (selected_book->GetPageCount() > 0 && !needs_relayout &&
      !selected_book->IsOpenAbortRequested())
  {
    boot_trace::Boot("open book reuse begin");
    ReuseParsedBook(&app_);
    app_.SetCurrentBookSessionId(session_id);
    selected_book->SetLastOpenedTime((uint32_t)time(NULL));
    DBG_LOGF(&app_, "recently-opened: recording t=%lu for \"%s\"",
             (unsigned long)selected_book->GetLastOpenedTime(),
             selected_book->GetFileName() ? selected_book->GetFileName() : "?");
    if (app_.GetDeferredRelayoutBook() != app_.GetCurrentBook())
      ClearDeferredRelayoutState();
    app_.RequestStatusRedraw();
    app_.SetPrefsLayoutNoticePending(false);
    prefs->Write();
    ClearSavedRelayoutState(selected_book);
    ResetProgressAutosave(selected_book);
    boot_trace::Boot("open book reuse done");
    return 0;
  }

  OpenBookRelayoutState relayout_state =
      CaptureRelayoutState(selected_book, needs_relayout);
  ClearDeferredRelayoutState();
  if (app_.IsOpeningPending() && app_.GetOpeningBook())
  {
    DBG_LOGF(&app_, "BOOK open reset: cancelling stale opening session=%u book=%s",
             app_.GetOpeningSessionId(), SafeBookName(app_.GetOpeningBook()));
    app_.GetOpeningBook()->CancelAsyncReflowOpen();
  }
  ResetOpeningState(&app_);

  // While parsing a new book, avoid displaying stale browser highlight state.
  DrawOpeningSplash(&app_);
  app_.SetOpeningSpineProgress(0, 0);
  app_.SetOpeningDrawnProgressSeq(0);
  if (app_.ShouldAbortWork())
  {
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return BOOK_ERR_CANCELLED;
  }

  if (selected_book->format == FORMAT_EPUB || book_ext_utils::IsMobiFamily(selected_book->GetFileName()) ||
      book_ext_utils::IsFb2Family(selected_book->GetFileName()) ||
      book_ext_utils::IsDocx(selected_book->GetFileName())) {
    app_.PauseBrowserJobs();
    DetachCurrentBookForSwitch(&app_, selected_book, session_id,
                               "reflow-preparation");
    selected_book->SetOpenSessionId(session_id);
    preparation_.reset(new (std::nothrow) ReflowPreparation);
    const std::string source = std::string(selected_book->GetFolderName()) +
                               "/" + selected_book->GetFileName();
    cache_label_.clear();
    if (!preparation_ ||
        !preparation_->Begin(selected_book, source,
                             debug_runtime::DisableReflowPageResidency() ? 0
                             : app_.IsNew3dsDevice() ? 2u * 1024u * 1024u
                                                     : 512u * 1024u,
                             app_.IsNew3dsDevice())) {
      cache_label_ = preparation_ ? preparation_->Label() : "not enough memory to prepare book";
      cache_label_ += "; B: back";
      if (preparation_) preparation_->Cancel();
      preparation_.reset();
      selected_book->Close();
      app_.SetCurrentBook(nullptr);
      DrawOpeningSplashImpl(&app_, 0, 0, cache_label_.c_str());
    }
    cache_preparing_ = selected_book;
    cache_draw_ms_ = 0;
    app_.SetOpeningPending(true);
    app_.SetOpeningBook(selected_book);
    app_.SetOpeningSessionId(session_id);
    app_.SetOpeningNeedsRelayout(relayout_state.needs_relayout);
    app_.SetOpeningOldPageCount(relayout_state.old_page_count);
    app_.SetOpeningOldPosition(relayout_state.old_position);
    app_.MutableOpeningOldBookmarks() = relayout_state.old_bookmarks;
    app_.SetMode(AppMode::Opening);
    return 0;
  }

  if (use_async_reflow)
  {
    boot_trace::Boot("open book async path begin");
    if (switching_books)
    {
      app_.PauseBrowserJobs();
    }
    DetachCurrentBookForSwitch(&app_, selected_book, session_id, "async-open");
    app_.SetOpeningPending(true);
    app_.SetOpeningBook(selected_book);
    app_.SetOpeningSessionId(session_id);
    app_.SetOpeningNeedsRelayout(relayout_state.needs_relayout);
    app_.SetOpeningOldPageCount(relayout_state.old_page_count);
    app_.SetOpeningOldPosition(relayout_state.old_position);
    app_.MutableOpeningOldBookmarks() = relayout_state.old_bookmarks;
    app_.SetOpeningStartedAtMs(osGetTime());
    app_.ApplyRenderOrientation(app_.portrait_orientation);
    app_.SetMode(AppMode::Opening);
    if (selected_book->StartAsyncReflowOpen(session_id))
    {
      boot_trace::Boot("open book async submitted");
      DBG_LOGF(&app_, "REFLOW: async open submitted session=%u book=%s",
               session_id,
               selected_book->GetFileName()
                   ? selected_book->GetFileName()
                   : "");
      return 0;
    }
    boot_trace::Boot("open book async fallback");
    ResetOpeningState(&app_);
    app_.SetMode(AppMode::Browser);
    DBG_LOGF(&app_, "REFLOW: async open fallback book=%s",
             selected_book->GetFileName()
                 ? selected_book->GetFileName()
                 : "");
  }
  boot_trace::Boot("open book sync parse begin");
  if (u8 err = OpenSelectedBook(&app_, session_id))
  {
    boot_trace::Boot("open book sync parse failed");
    CloseFailedOpenBook(&app_, selected_book, session_id,
                        err == BOOK_ERR_CANCELLED ? "cancelled"
                                                  : "sync-open-failed");
    app_.SetCurrentBook(nullptr);
    app_.SetCurrentBookSessionId(0);
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return err;
  }
  boot_trace::Boot("open book sync parse done");
  if (app_.ShouldAbortWork() || selected_book->IsOpenAbortRequested())
  {
    boot_trace::Boot("open book post parse abort");
    CloseFailedOpenBook(&app_, selected_book, session_id, "post-open-abort");
    app_.SetCurrentBook(nullptr);
    app_.SetCurrentBookSessionId(0);
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return BOOK_ERR_CANCELLED;
  }
  app_.SetCurrentBook(selected_book);
  app_.SetCurrentBookSessionId(session_id);
  bookcurrent_ = app_.GetCurrentBook();
  // Remember which layout generation produced these pages.
  bookcurrent_->SetLayoutRevision(app_.GetLayoutRevision());
  ResetBookRenderState(&app_, true,
                       "OpenBook: reset text renderer state (new open)");

  int pageCount = bookcurrent_->GetPageCount();
  DBG_LOGF(&app_, "Generated %d pages", pageCount);

  if (pageCount <= 0)
  {
    boot_trace::Boot("open book pages zero");
    app_.PrintStatus("error: book has no parsed pages");
    CloseFailedOpenBook(&app_, bookcurrent_, session_id, "pages-zero");
    app_.SetCurrentBook(nullptr);
    app_.SetCurrentBookSessionId(0);
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return 253;
  }

  // Keep the reader roughly in the same part of the book after repagination.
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

  EnsureBookMode(&app_, "OpenBook: switched mode to APP_MODE_BOOK");
  if (app_.ShouldAbortWork())
  {
    CloseFailedOpenBook(&app_, bookcurrent_, session_id, "post-mode-abort");
    app_.SetCurrentBook(nullptr);
    app_.SetCurrentBookSessionId(0);
    app_.SetMode(AppMode::Browser);
    app_.SetBrowserDirty(true);
    return BOOK_ERR_CANCELLED;
  }

  bookcurrent_->SetLastOpenedTime((uint32_t)time(NULL));
  DBG_LOGF(&app_, "recently-opened: recording t=%lu for \"%s\"",
           (unsigned long)bookcurrent_->GetLastOpenedTime(),
           bookcurrent_->GetFileName() ? bookcurrent_->GetFileName() : "?");

  if (bookcurrent_->HasPendingMobiPageCacheSave())
  {
    boot_trace::Boot("open book cache save begin");
    DrawOpeningSplashImpl(&app_, 0, 0, "saving cache...");
#ifdef DSLIBRIS_DEBUG
    u64 t0_flush2 = osGetTime();
#endif
    bookcurrent_->FlushPendingCacheSaves();
    boot_trace::Boot("open book cache save done");
#ifdef DSLIBRIS_DEBUG
    DBG_LOGF(&app_, "FlushPendingCacheSaves (reopen): ms=%u", (unsigned)(osGetTime() - t0_flush2));
#endif
  }

  // Cache-save progress keeps the portrait splash active until this point.
  if (app_.render_orientation != app_.reader_layout.orientation)
    app_.ApplyRenderOrientation(app_.reader_layout.orientation);
  if (bookcurrent_->GetPosition() >= pageCount)
    bookcurrent_->SetPosition(0);
  book_nav::DrawPage(bookcurrent_, ts);
  boot_trace::Boot("open book first page drawn");
  if (bookcurrent_ && bookcurrent_->IsFixedLayout())
    app_.SetPdfDeferredReadyAtMs(
        book_renderer::HasPendingFixedLayoutDeferredWork(bookcurrent_)
            ? (osGetTime() + book_renderer::GetFixedLayoutDeferredDelayMs(bookcurrent_))
            : 0);
  app_.RequestStatusRedraw();
  app_.SetPrefsLayoutNoticePending(false);
  prefs->Write();
  ClearSavedRelayoutState(bookcurrent_);
  ResetProgressAutosave(bookcurrent_);
  boot_trace::Boot("open book done");
  return 0;
}
