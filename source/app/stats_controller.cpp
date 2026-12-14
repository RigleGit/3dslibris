/*
    3dslibris - stats_controller.cpp

    Reading statistics glue: feeds the session tracker from the main loop and
    draws the statistics screen. The logic itself lives in stats/reading_stats.

    Idle rule: the reading clock runs while the user gives any input (buttons,
    circle pad or touch) at least every kIdleThresholdMs (2 minutes). After
    that the session ends at the last input + 2 minutes and a new one starts
    with the next input. HOME/sleep, closing the book and exit end it at once.
    The file is written only when a session ends, every few minutes during a
    long session on a frame without input, and at shutdown.
*/

#include "app/stats_controller.h"

#include <3ds.h>
#include <stdio.h>
#include <time.h>

#include "app/app.h"
#include "book/book.h"
#include "formats/common/fixed_layout_gpu_renderer.h"
#include "shared/debug_log.h"
#include "shared/path_constants.h"
#include "shared/text_unicode_utils.h"
#include "ui/text.h"

namespace {

bool IsBookContextMode(AppMode mode, bool book_settings) {
  switch (mode) {
  case AppMode::Book:
  case AppMode::Bookmarks:
  case AppMode::Chapters:
  case AppMode::Search:
  case AppMode::ImageViewer:
  case AppMode::BookInfo:
    return true;
  case AppMode::Prefs:
  case AppMode::PrefsFont:
  case AppMode::PrefsFontBold:
  case AppMode::PrefsFontItalic:
  case AppMode::PrefsFontBoldItalic:
    return book_settings;
  default:
    return false;
  }
}

uint32_t WallNow() {
  const time_t t = time(NULL);
  return t > 0 ? (uint32_t)t : 0;
}

std::string Fit(Text *ts, const std::string &text, int width) {
  const unsigned chars =
      ts->GetCharCountInsideWidth(text.c_str(), TEXT_STYLE_BROWSER, (u8)width);
  return text.substr(
      0, text_unicode_utils::Utf8BytesForDisplayChars(text.c_str(), chars));
}

// Minutes left for the shown book; -1 when unknown. For the open book the
// reader's own pace estimate (the one behind the status bar ETA) wins; for
// the rest the persisted seconds per page, then plain extrapolation of time
// spent against progress.
int EstimateMinutesLeft(Book *book, const reading_stats::BookStats *st,
                        bool is_current) {
  if (st && st->finished)
    return 0;
  if (is_current && book->HasReadingPaceEstimate()) {
    const int m = book->EstimateRemainingBookMinutes();
    if (m >= 0)
      return m;
  }
  if (!st)
    return -1;
  const int count = (int)book->GetPageCount();
  const uint32_t spp = reading_stats::Store::SecondsPerPage(*st);
  if (count > 1 && spp > 0) {
    int left = count - 1 - book->GetPosition();
    if (left < 0)
      left = 0;
    return reading_stats::RemainingMinutes((uint32_t)left, spp);
  }
  if (st->progress_permille >= 50 && st->total_seconds >= 300) {
    const uint64_t secs = (uint64_t)st->total_seconds *
                          (1000 - st->progress_permille) /
                          st->progress_permille;
    return (int)((secs + 59) / 60);
  }
  return -1;
}

} // namespace

StatsController::StatsController(App &app)
    : app_(app), store_(), tracker_(&store_), cached_book_(nullptr),
      wait_release_(false) {}

bool StatsController::BuildKey(Book *book, std::string *key) const {
  if (!book || book->IsBrowserFolder() || !book->GetFileName() ||
      !book->GetFileName()[0])
    return false;
  *key = reading_stats::Store::KeyFor(book->GetFolderName(), book->GetFileName());
  return true;
}

void StatsController::Load() {
  const bool ok = store_.Load(paths::GetReadingStatsFile(),
                              paths::GetReadingStatsBackupFile());
#ifdef DSLIBRIS_DEBUG
  DBG_LOGF(&app_, "STATS load ok=%d books=%u total_s=%u days=%u", ok ? 1 : 0,
           (unsigned)store_.BookCount(), (unsigned)store_.total_seconds(),
           (unsigned)store_.days().size());
#else
  (void)ok;
#endif
}

void StatsController::Tick(const FrameInput &input) {
  Book *book = app_.GetCurrentBook();
  const bool reading =
      book && !book->IsBrowserFolder() && book->GetPageCount() > 0 &&
      IsBookContextMode(app_.GetMode(), app_.IsBookSettingsContext());
  const uint64_t now_ms = osGetTime();
  if (!reading) {
    tracker_.Tick(now_ms, WallNow(), NULL, false);
    cached_book_ = nullptr;
    return;
  }
  if (book != cached_book_) {
    if (!BuildKey(book, &cached_key_)) {
      tracker_.Tick(now_ms, WallNow(), NULL, false);
      return;
    }
    cached_book_ = book;
  }
  reading_stats::BookView view;
  view.key = cached_key_.c_str();
  view.position = book->GetPosition();
  view.page_count = (int)book->GetPageCount();
  const bool active_input =
      input.keys_down != 0 || input.keys_held != 0 || input.touch_active;
  tracker_.Tick(now_ms, WallNow(), &view, active_input);
}

void StatsController::EndSession() {
  tracker_.EndSession(osGetTime(), WallNow());
}

void StatsController::Flush(bool force) {
  const uint64_t now_ms = osGetTime();
  if (!store_.dirty() || (!force && !tracker_.ShouldFlush(now_ms)))
    return;
  const bool ok = store_.Save(paths::GetReadingStatsFile(),
                              paths::GetReadingStatsTempFile(),
                              paths::GetReadingStatsBackupFile());
  // A failed write retries after the periodic interval, not every frame.
  if (ok)
    tracker_.FlushDone(now_ms);
  else
    tracker_.FlushFailed(now_ms);
#ifdef DSLIBRIS_DEBUG
  DBG_LOGF(&app_, "STATS flush ok=%d books=%u total_s=%u forced=%d", ok ? 1 : 0,
           (unsigned)store_.BookCount(), (unsigned)store_.total_seconds(),
           force ? 1 : 0);
#else
  (void)ok;
#endif
}

bool StatsController::IsFinished(Book *book) const {
  std::string key;
  if (!BuildKey(book, &key))
    return false;
  const reading_stats::BookStats *st = store_.Find(key);
  return st && st->finished;
}

void StatsController::ToggleFinished(Book *book) {
  std::string key;
  if (!BuildKey(book, &key))
    return;
  const reading_stats::BookStats *st = store_.Find(key);
  const bool now_finished = !(st && st->finished);
  store_.SetFinished(key, now_finished, WallNow());
  tracker_.RequestFlush();
  app_.MarkBrowserDirty();
  app_.PrintStatus(now_finished ? "Marked as finished" : "Marked as unread");
}

Book *StatsController::ShownBook() const {
  Book *book = app_.GetCurrentBook();
  if (book && !book->IsBrowserFolder())
    return book;
  book = app_.GetSelectedBook();
  return (book && !book->IsBrowserFolder()) ? book : nullptr;
}

void StatsController::Open() {
  Text *ts = app_.ts.get();
  fixed_layout_gpu::Software(ts, true);
  ts->SetTopScreenWideMode(false);
  app_.ApplyRenderOrientation(app_.portrait_orientation);
  back_button_.Init(ts);
  back_button_.SetStyle(BUTTON_STYLE_SETTING);
  back_button_.Move(5, 282);
  back_button_.Resize(230, 30);
  back_button_.Label("back to settings");
  finished_button_.Init(ts);
  finished_button_.SetStyle(BUTTON_STYLE_SETTING);
  finished_button_.Move(5, 246);
  finished_button_.Resize(230, 30);
  wait_release_ = true;
  app_.SetMode(AppMode::Stats);
  Draw();
}

void StatsController::RunFrame(const FrameInput &input) {
  if (wait_release_) {
    if (!input.keys_held)
      wait_release_ = false;
    return;
  }
  Book *book = ShownBook();
  const auto touch = input.MapTouch(app_.portrait_orientation);
  const bool touched = (input.keys_down & KEY_TOUCH) != 0;
  if ((input.keys_down & (app_.key.b | app_.key.a | app_.key.start |
                          app_.key.select)) ||
      (touched && back_button_.EnclosesPoint(touch.x, touch.y))) {
    app_.ShowSettingsView(false);
    return;
  }
  if (book && ((input.keys_down & app_.key.x) ||
               (touched && finished_button_.EnclosesPoint(touch.x, touch.y)))) {
    ToggleFinished(book);
    Draw();
    return;
  }
  if (app_.ts->HasDirtyScreens())
    Draw();
}

void StatsController::Draw() {
  Text *ts = app_.ts.get();
  const int style = ts->GetStyle(), size = ts->GetPixelSize(),
            bottom = ts->margin.bottom;
  const bool wrap = ts->IsAutoWrapEnabled();
  ts->SetStyle(TEXT_STYLE_BROWSER);
  ts->SetPixelSize(10);
  ts->SetAutoWrapEnabled(false);
  ts->margin.bottom = 0;

  const uint32_t wall = WallNow();
  const uint32_t today = reading_stats::DayOf(wall);
  char line[96], a[24], b[24];
  const int kX = 6;
  int y = 24;
  const int kPitch = 28;

  // Top screen: global figures.
  ts->SetScreen(ts->screenleft);
  ts->ClearScreen();
  ts->SetPen(kX, y);
  ts->PrintString("reading statistics");
  y += kPitch + 6;

  reading_stats::FormatDuration(store_.SecondsOnDay(today), a, sizeof(a));
  snprintf(line, sizeof(line), "today: %s", a);
  ts->SetPen(kX, y);
  ts->PrintString(line);
  y += kPitch;

  reading_stats::FormatDuration(
      store_.SecondsInRange(today >= 6 ? today - 6 : 0, today), a, sizeof(a));
  snprintf(line, sizeof(line), "this week (7 days): %s", a);
  ts->SetPen(kX, y);
  ts->PrintString(line);
  y += kPitch;

  uint32_t cur = 0, best = 0;
  store_.Streaks(today, &cur, &best);
  snprintf(line, sizeof(line), "streak: %u day%s (best %u)", (unsigned)cur,
           cur == 1 ? "" : "s", (unsigned)best);
  ts->SetPen(kX, y);
  ts->PrintString(line);
  y += kPitch;

  reading_stats::FormatDuration(store_.total_seconds(), a, sizeof(a));
  snprintf(line, sizeof(line), "total time: %s", a);
  ts->SetPen(kX, y);
  ts->PrintString(line);
  y += kPitch;

  snprintf(line, sizeof(line), "books finished this year: %u",
           (unsigned)store_.BooksFinishedInYear(
               reading_stats::YearOfDay(today)));
  ts->SetPen(kX, y);
  ts->PrintString(line);
  y += kPitch;

  snprintf(line, sizeof(line), "books finished in total: %u",
           (unsigned)store_.BooksFinishedTotal());
  ts->SetPen(kX, y);
  ts->PrintString(line);
  y += kPitch;

  const int pph = store_.AveragePagesPerHour();
  if (pph >= 0)
    snprintf(line, sizeof(line), "average: %d pages/hour", pph);
  else
    snprintf(line, sizeof(line), "average: not enough data yet");
  ts->SetPen(kX, y);
  ts->PrintString(line);
  y += kPitch;

  snprintf(line, sizeof(line), "sessions: %u   pages read: %u",
           (unsigned)store_.total_sessions(), (unsigned)store_.total_pages());
  ts->SetPen(kX, y);
  ts->PrintString(line);

  // Bottom screen: the current or selected book.
  ts->SetScreen(ts->screenright);
  ts->ClearScreen();
  app_.DrawBottomGradientBackground();
  Book *book = ShownBook();
  y = 24;
  std::string key;
  const reading_stats::BookStats *st = nullptr;
  if (book && BuildKey(book, &key))
    st = store_.Find(key);
  if (!book) {
    ts->SetPen(kX, y);
    ts->PrintString("no book selected");
  } else {
    const bool is_current = book == app_.GetCurrentBook();
    const char *title = (book->GetTitle() && book->GetTitle()[0])
                            ? book->GetTitle()
                            : book->GetFileName();
    ts->SetPen(kX, y);
    ts->PrintString(Fit(ts, title ? title : "", 224).c_str());
    y += kPitch;

    if (st && st->finished) {
      reading_stats::FormatDate(st->finished_at, a, sizeof(a));
      snprintf(line, sizeof(line), "finished on %s", a);
    } else if (st && st->progress_permille > 0) {
      snprintf(line, sizeof(line), "%u%% read",
               (unsigned)(st->progress_permille / 10));
    } else {
      snprintf(line, sizeof(line), "not started");
    }
    ts->SetPen(kX, y);
    ts->PrintString(line);
    y += kPitch;

    reading_stats::FormatDuration(st ? st->total_seconds : 0, a, sizeof(a));
    snprintf(line, sizeof(line), "time spent: %s", a);
    ts->SetPen(kX, y);
    ts->PrintString(line);
    y += kPitch;

    snprintf(line, sizeof(line), "sessions: %u   pages read: %u",
             st ? (unsigned)st->sessions : 0u,
             st ? (unsigned)st->pages_read : 0u);
    ts->SetPen(kX, y);
    ts->PrintString(line);
    y += kPitch;

    reading_stats::FormatDate(st ? st->last_read : 0, a, sizeof(a));
    snprintf(line, sizeof(line), "last read: %s", a);
    ts->SetPen(kX, y);
    ts->PrintString(line);
    y += kPitch;

    const int left = EstimateMinutesLeft(book, st, is_current);
    if (left < 0) {
      snprintf(line, sizeof(line), "time to finish: not enough data");
    } else if (left == 0) {
      snprintf(line, sizeof(line), "time to finish: done");
    } else {
      reading_stats::FormatDuration((uint32_t)left * 60, b, sizeof(b));
      snprintf(line, sizeof(line), "time to finish: ~%s", b);
    }
    ts->SetPen(kX, y);
    ts->PrintString(line);

    finished_button_.Label(st && st->finished ? "mark as unread  (X)"
                                              : "mark as finished  (X)");
    finished_button_.Draw(false);
  }
  back_button_.Draw(false);

  ts->margin.bottom = bottom;
  ts->SetAutoWrapEnabled(wrap);
  ts->SetPixelSize(size);
  ts->SetStyle(style);
  ts->MarkAllScreensDirty();
}

// App forwarding.
void App::LoadReadingStats() { stats_controller_->Load(); }
void App::TickReadingStats(const FrameInput &input) { stats_controller_->Tick(input); }
void App::EndReadingSession() { stats_controller_->EndSession(); }
void App::FlushReadingStats(bool force) { stats_controller_->Flush(force); }
void App::ToggleBookFinished(Book *book) { stats_controller_->ToggleFinished(book); }
bool App::IsBookFinished(Book *book) const { return stats_controller_->IsFinished(book); }
const reading_stats::Store &App::ReadingStats() const { return stats_controller_->store(); }
void App::OpenStats() { stats_controller_->Open(); }
void App::RunStatsFrame(const FrameInput &input) { stats_controller_->RunFrame(input); }
