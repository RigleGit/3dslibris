/*
    3dslibris - app_browser.cpp
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Changes by Rigle (summary):
    - Native FS-based book discovery and UTF-8 normalization hardening.
    - Browser cover cache/preload integration and deferred metadata jobs.
    - Touch navigation and footer interactions adapted to 3DS orientation.
*/

#include "app/app.h"
#include "app/library_controller.h"
#include "shared/orientation_utils.h"
#include "shared/screen_dimensions.h"
#include "shared/sd_space_monitor.h"
#include "ui/notice_popup.h"
#include "ui/notice_queue.h"

#include <algorithm>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <vector>

#include <3ds.h>

#include "book/book.h"
#include "book/book_parser.h"
#include "ui/browser_nav.h"
#include "formats/common/book_error.h"
#include "ui/button.h"
#include "ui/screen_layout_constants.h"
#include "menus/chapter_menu.h"
#include "shared/debug_log.h"
#include "formats/cbz/cbz_parser.h"
#include "formats/epub/epub_parser.h"
#include "formats/fb2/fb2_parser.h"
#include "formats/mobi/mobi_parser.h"
#include "formats/pdf/pdf_parser.h"
#include "parse.h"
#include "shared/app_flow_utils.h"
#include "shared/color_utils.h"
#include "library/browser_cover_cache_utils.h"
#include "library/browser_folder_input_utils.h"
#include "library/cover_cache.h"
#include "library/browser_grid_view.h"
#include "library/browser_job_queue_utils.h"
#include "library/browser_list_view.h"
#include "library/browser_presentation_utils.h"
#include "library/browser_view_utils.h"
#include "library/browser_warmup_utils.h"
#include "shared/color_utils.h"
#include "shared/debug_runtime_mode.h"
#include "shared/string_utils.h"
#include "library/browser_touch_gesture_utils.h"
#include "settings/prefs.h"
#include "settings/color_mode_cycle.h"
#include "shared/path_constants.h"
#include "ui/text.h"
#include "shared/utf8_utils.h"
#include "app/version.h"

#ifndef UTF8_FILENAME_DIAG
#define UTF8_FILENAME_DIAG 0
#endif

#ifndef BROWSER_COVER_TRACE
#define BROWSER_COVER_TRACE 0
#endif

#ifndef BROWSER_JOB_TRACE
#define BROWSER_JOB_TRACE 0
#endif

namespace {

static BrowserViewMode CurrentBrowserViewMode(const App &app) {
  if (!app.prefs)
    return BROWSER_VIEW_GALLERY;
  return app.prefs->browser_view_mode;
}

static int CurrentBrowserPageSize(const App &app) {
  return browser_view_utils::PageSize(CurrentBrowserViewMode(app));
}

static int CurrentBrowserColumnCount(const App &app) {
  return browser_view_utils::ColumnCount(CurrentBrowserViewMode(app));
}

} // namespace

void LibraryController::LayoutBrowserNavButtons() {
  const bool in_folder = app_.IsBrowserInsideFolder();
  // Four buttons do not fit with icons: inside a folder the labels go alone.
  const auto icon = [in_folder](UiButtonIconId id) {
    return in_folder ? UI_BUTTON_ICON_NONE : id;
  };
  app_.buttonback.Move(in_folder ? 130 : screen_layout::kFooterLeftX, screen_layout::kFooterY);
  app_.buttonback.Resize(52, screen_layout::kFooterButtonH);
  app_.buttonback.Label("back");
  app_.buttonback.SetIcon(icon(UI_BUTTON_ICON_BACK));

  app_.buttonprev.Move(screen_layout::kFooterLeftX, screen_layout::kFooterY);
  app_.buttonprev.Resize(in_folder ? 52 : screen_layout::kFooterNavW, screen_layout::kFooterButtonH);
  app_.buttonprev.Label("prev");
  app_.buttonprev.SetIcon(icon(UI_BUTTON_ICON_PREV));

  app_.buttonnext.Move(in_folder ? 186 : screen_layout::kFooterRightX, screen_layout::kFooterY);
  app_.buttonnext.Resize(in_folder ? 52 : screen_layout::kFooterNavW, screen_layout::kFooterButtonH);
  app_.buttonnext.Label("next");
  app_.buttonnext.SetIcon(icon(UI_BUTTON_ICON_NEXT));

  app_.buttonprefs.Move(in_folder ? 56 : screen_layout::kFooterMidX, screen_layout::kFooterY);
  app_.buttonprefs.Resize(in_folder ? 70 : screen_layout::kFooterMidW, screen_layout::kFooterButtonH);
  app_.buttonprefs.Label("settings");
  app_.buttonprefs.SetIcon(icon(UI_BUTTON_ICON_GEAR));
}

// NOTE: UnloadNonVisibleBrowserCoverCaches / LoadVisibleBrowserCoverCaches
// moved to app_browser_covers.cpp.

namespace {

static BrowserGridMarqueeState g_marquee;
static browser_touch_gesture::State g_touch_gesture;

} // namespace

void LibraryController::ResetBrowserMarquee() {
  g_marquee.Reset();
  g_touch_gesture.Reset();
}

// NOTE: job-queue and warmup methods (HasQueuedJob, PrioritizeSelectedBookJobs,
// EnqueueJob, QueueBookWarmup, TickBrowserWarmup, QueueTocResolve, ProcessJobs,
// PauseBrowserJobs) moved to app_browser_jobs.cpp.

void LibraryController::browser_handleevent(const FrameInput &input) {
  if (app_.ShouldAbortWork())
    return;

  const u32 keys = input.keys_down;
#ifdef DSLIBRIS_DEBUG
  if (keys) {
    DBG_LOGF(&app_, "BROWSER handleevent keys=0x%08lx",
             (unsigned long)keys);
  }
#endif
  auto map_grid_nav = [&](u32 key_down, BrowserNavMove *move) -> bool {
    const u32 nav_down = app_.key.ddown | app_.key.down;
    const u32 nav_up = app_.key.dup | app_.key.up;
    const u32 nav_left = app_.key.dleft | app_.key.left;
    const u32 nav_right = app_.key.dright | app_.key.right;
    if (!move)
      return false;
    if (!orientation_utils::IsTurnedRight(app_.render_orientation)) {
      // Turned Left (right-handed): rotate d-pad mapping so directional input
      // follows the visual page orientation.
      if (key_down & nav_down) {
        *move = BROWSER_NAV_RIGHT;
        return true;
      }
      if (key_down & nav_up) {
        *move = BROWSER_NAV_LEFT;
        return true;
      }
      if (key_down & nav_left) {
        *move = BROWSER_NAV_DOWN;
        return true;
      }
      if (key_down & nav_right) {
        *move = BROWSER_NAV_UP;
        return true;
      }
      return false;
    }

    // Turned Right (left-handed): rotate d-pad mapping so directional intent
    // matches the on-screen grid orientation.
    if (key_down & nav_down) {
      *move = BROWSER_NAV_LEFT;
      return true;
    }
    if (key_down & nav_up) {
      *move = BROWSER_NAV_RIGHT;
      return true;
    }
    if (key_down & nav_left) {
      *move = BROWSER_NAV_UP;
      return true;
    }
    if (key_down & nav_right) {
      *move = BROWSER_NAV_DOWN;
      return true;
    }
    return false;
  };
  const u32 release_mask = KEY_TOUCH | app_.key.a | app_.key.b | app_.key.x |
                           app_.key.y | app_.key.start | app_.key.select |
                           app_.key.dup | app_.key.ddown | app_.key.dleft |
                           app_.key.dright | app_.key.up | app_.key.down |
                           app_.key.left | app_.key.right | app_.key.l |
                           app_.key.r | app_.key.zl | app_.key.zr;
  if (app_.IsBrowserWaitingInputRelease()) {
    // A touch still held from another screen must not start or finish a tap.
    g_touch_gesture.Reset();
    const u64 now = input.timestamp_ms;
    if (input.keys_held & release_mask &&
        !browser_warmup_utils::ShouldForceClearInputRelease(
            now, app_.GetBrowserLastInteractionMs(), true))
      return;
    app_.SetBrowserWaitingInputRelease(false);
    if (browser_warmup_utils::ShouldForceClearInputRelease(
            now, app_.GetBrowserLastInteractionMs(), true))
      app_.SetBrowserLastInteractionMs(now);
    return;
  }

  // Notices (SD card, release notes) are modal: A/B or a tap closes the
  // current one, D-pad/drag scrolls. The library is drawn turned, so map raw
  // touch and directions onto the popup's logical axes first.
  if (notice_queue::HasPending()) {
    std::string text;
    const notice_queue::Kind kind = notice_queue::Current(&text);
    EnsureNoticeWrapped(kind, text);
    FrameInput notice_input =
        notice_popup::ToLogicalInput(input, app_.render_orientation);
    if (input.keys_down & (app_.key.a | app_.key.b))
      notice_input.keys_down |= KEY_A;
    const notice_popup::Action action = notice_popup::HandleInput(
        notice_input, &notice_scroll_, &notice_touch_,
        notice_popup::LineHeight(app_.ts.get()));
    if (action == notice_popup::kClose) {
      if (notice_queue::DismissCurrent() == notice_queue::kReleaseNotes &&
          app_.prefs) {
        app_.prefs->last_seen_version = VERSION;
        app_.prefs->RequestWrite();
      }
      notice_text_.clear();
      app_.SetBrowserWaitingInputRelease(true);
      app_.SetBrowserLastInteractionMs(input.timestamp_ms);
      app_.ts->MarkScreenDirty(app_.ts->screenbottom);
      app_.SetBrowserDirty(true);
    } else if (action == notice_popup::kScrolled) {
      app_.ts->MarkScreenDirty(app_.ts->screenbottom);
      app_.SetBrowserDirty(true);
    }
    return;
  }

  // Held input and edge presses also count as activity, even when the
  // selection cannot move. Do not start an indivisible job just after release.
  if (input.keys_down || input.keys_held)
    app_.SetBrowserLastInteractionMs(input.timestamp_ms);

  auto navigateSelection = [&](BrowserNavMove move) {
    if (app_.BookCount() <= 0)
      return;
    const int old_page_start = app_.GetBrowserPageStart();
    Book *old_selected = app_.GetSelectedBook();
    const int page_size = CurrentBrowserPageSize(app_);
    const int columns = CurrentBrowserColumnCount(app_);
    const int old_index = app_.GetBookIndex(app_.GetSelectedBook());
    if (old_index < 0)
      return;
    const int old_index_on_page = old_index - old_page_start;
    const int books_remaining = app_.BookCount() - old_page_start;
    const int visible_on_page =
        (books_remaining < page_size) ? books_remaining : page_size;

    // At the edges of the current page, overflow d-pad navigation into a page
    // flip rather than clamping in place.
    if (columns == 1) {
      // List mode: top item + backward → prev page; bottom item + forward → next page.
      if (move == BROWSER_NAV_LEFT && old_index_on_page == 0) {
        browser_prevpage();
        return;
      }
      if (move == BROWSER_NAV_RIGHT && old_index_on_page == visible_on_page - 1) {
        browser_nextpage();
        return;
      }
    } else {
      // Gallery mode: left-column item + left → prev page; right-column item + right → next page.
      if (move == BROWSER_NAV_LEFT && old_index_on_page % columns == 0) {
        browser_prevpage();
        return;
      }
      if (move == BROWSER_NAV_RIGHT &&
          old_index_on_page % columns == columns - 1) {
        browser_nextpage();
        return;
      }
    }

    BrowserNavState state = {old_index, old_page_start};
    state = BrowserNavMoveSelection(state, app_.BookCount(), page_size, columns,
                                    move);
    if (state.selected_index < 0 || state.selected_index >= app_.BookCount())
      return;
    app_.SetBrowserPageStart(state.page_start);
    app_.SetSelectedBook(app_.books[state.selected_index]);
    if (app_.GetBrowserPageStart() != old_page_start)
      LoadVisibleBrowserCoverCaches();
    if (app_.GetSelectedBook() != old_selected) {
      g_marquee.Reset();
      PrioritizeSelectedBookJobs(app_.GetSelectedBook());
      app_.SetBrowserLastInteractionMs(osGetTime());
    }
    app_.SetBrowserDirty(true);
  };

  BrowserNavMove nav_move = BROWSER_NAV_LEFT;
  const bool has_grid_nav = map_grid_nav(keys, &nav_move);

  if (browser_folder_input_utils::ShouldLeaveFolder(keys, app_.key.b,
                                                    app_.key.start)) {
    if (IsInsideFolder())
      LeaveFolder();
  } else if (keys & app_.key.a) {
    OpenSelectedBrowserEntry();
  } else if (has_grid_nav) {
    navigateSelection(nav_move);
  } else if (keys & app_.key.l) {
    browser_prevpage();
  } else if (keys & app_.key.r) {
    browser_nextpage();
  }

  else if (keys & app_.key.x) {
    settings::CycleColorMode(app_.ts.get(), &app_.colorMode, app_.prefs.get());
    g_marquee.Reset();
    app_.SetBrowserDirty(true);
  }

  else if (keys & app_.key.y) {
    OpenLibrarySearch();
  }

  else if (keys & app_.key.select) {
    app_.ShowSettingsView(false);
  }

  // Touch is handled outside the key chain: a tap/hold decision needs the held
  // and release frames too, not only the touch-down edge.
  const bool other_key_edge = (keys & ~(u32)KEY_TOUCH) != 0;
  if (other_key_edge || app_.GetMode() != AppMode::Browser) {
    g_touch_gesture.Reset();
    return;
  }
  const bool touching = (input.keys_held & KEY_TOUCH) != 0;
  const bool touch_down_edge = (keys & KEY_TOUCH) != 0 && !other_key_edge;
  if (!touching && !touch_down_edge && !g_touch_gesture.active)
    return;

  auto hitsButtonAt = [&](Button &button, int px, int py, int slack) {
    if (slack <= 0)
      return button.EnclosesPoint((u16)px, (u16)py);
    for (int dy = -slack; dy <= slack; dy += slack) {
      for (int dx = -slack; dx <= slack; dx += slack) {
        int x = px + dx;
        int y = py + dy;
        if (x < 0 || y < 0 || x > 239 || y > 319)
          continue;
        if (button.EnclosesPoint((u16)x, (u16)y))
          return true;
      }
    }
    return false;
  };

  // Cell under (x, y): coarse cover + title/progress hit-test first, then the
  // cover buttons with slack. Returns a book index or -1.
  auto cellAt = [&](int x, int y) -> int {
    if (x < 0 || y < 0 || x > 239 || y > 319)
      return -1;
    int book_idx = -1;
    if (CurrentBrowserViewMode(app_) == BROWSER_VIEW_LIST) {
      book_idx = browser_list_view::HitTestBookIndex(
          x, y, app_.GetBrowserPageStart(), app_.BookCount(),
          CurrentBrowserPageSize(app_));
    } else {
      book_idx = browser_grid_view::HitTestBookIndex(
          x, y, app_.GetBrowserPageStart(), app_.BookCount());
      if (book_idx < 0) {
        for (int i = app_.GetBrowserPageStart();
             (i < app_.BookCount()) &&
             (i < app_.GetBrowserPageStart() + APP_BROWSER_BUTTON_COUNT);
             i++) {
          if (hitsButtonAt(*app_.buttons[i - app_.GetBrowserPageStart()], x, y,
                           4)) {
            book_idx = i;
            break;
          }
        }
      }
    }
    return (book_idx >= 0 && book_idx < app_.BookCount()) ? book_idx : -1;
  };

  touchPosition mapped = app_.MapTouch(input);
  const int tx = (int)mapped.px;
  const int ty = (int)mapped.py;

  // Footer buttons act on touch-down, as before; they never start a gesture.
  if (touch_down_edge && tx >= 0 && ty >= 0 && tx <= 239 && ty <= 319) {
    if (hitsButtonAt(app_.buttonnext, tx, ty, 4)) {
      browser_nextpage();
      return;
    }
    if (hitsButtonAt(app_.buttonprev, tx, ty, 4)) {
      browser_prevpage();
      return;
    }
    if (hitsButtonAt(app_.buttonprefs, tx, ty, 4)) {
      app_.ShowSettingsView(false);
      return;
    }
    if (IsInsideFolder() && hitsButtonAt(app_.buttonback, tx, ty, 4)) {
      LeaveFolder();
      return;
    }
  }

  // Release frames carry no coordinates; the gesture only needs them while
  // the finger is down.
  const int cell = touching ? cellAt(tx, ty) : -1;
  const int gesture_cell = g_touch_gesture.cell;
  const browser_touch_gesture::Action action = browser_touch_gesture::Step(
      g_touch_gesture, false, touching, touch_down_edge, cell,
      input.timestamp_ms);
  if (action == browser_touch_gesture::ACTION_NONE)
    return;

  // The release frame has no coordinates; open the cell the tap started on.
  const int target =
      (action == browser_touch_gesture::ACTION_OPEN) ? gesture_cell : cell;
  if (target < 0 || target >= app_.BookCount())
    return;
  if (action == browser_touch_gesture::ACTION_SELECT) {
    if (app_.GetSelectedBook() != app_.books[target]) {
      app_.SetSelectedBook(app_.books[target]);
      g_marquee.Reset();
      PrioritizeSelectedBookJobs(app_.GetSelectedBook());
    }
    app_.SetBrowserLastInteractionMs(osGetTime());
    app_.SetBrowserDirty(true);
  } else if (action == browser_touch_gesture::ACTION_PREVIEW) {
    // Selection already follows touch-down; restart the marquee so the full
    // title scrolls from its start while the finger rests on the cell.
    g_marquee.Reset();
    app_.SetBrowserLastInteractionMs(osGetTime());
    app_.SetBrowserDirty(true);
  } else if (action == browser_touch_gesture::ACTION_OPEN) {
    if (app_.GetSelectedBook() != app_.books[target])
      app_.SetSelectedBook(app_.books[target]);
    OpenSelectedBrowserEntry();
  }
}

void LibraryController::browser_init(void) {
  // Buttons represent visible gallery slots, independently of book identity.
  // Re-initialization can reuse the same slots after a view/layout change.
  const int button_count = std::min(app_.BookCount(), APP_BROWSER_BUTTON_COUNT);
  while ((int)app_.buttons.size() > button_count) {
    delete app_.buttons.back();
    app_.buttons.pop_back();
  }
  for (int i = 0; i < button_count; i++) {
    int page_idx = i;
    int col = page_idx % browser_grid_view::kGridCols;
    int row = page_idx / browser_grid_view::kGridCols;

    if (i >= (int)app_.buttons.size())
      app_.buttons.push_back(new Button());
    app_.buttons[i]->Init(app_.ts.get());
    app_.buttons[i]->Resize(browser_grid_view::kCoverW + 4,
                            browser_grid_view::kCoverH + 4);
    app_.buttons[i]->Move(browser_grid_view::kGridX0 +
                              col * browser_grid_view::kCellW,
                          browser_grid_view::kGridY0 +
                              row * browser_grid_view::kCellH);

    // Cover extraction moved to browser_draw to avoid freezing at startup
    app_.buttons[i]->SetLabel1(std::string(""));

  }

  app_.buttonprev.Init(app_.ts.get());
  app_.buttonnext.Init(app_.ts.get());
  app_.buttonprefs.Init(app_.ts.get());
  app_.buttonback.Init(app_.ts.get());
  LayoutBrowserNavButtons();

  if (app_.BookCount() <= 0) {
    app_.SetBrowserPageStart(0);
    app_.SetSelectedBook(NULL);
    app_.SetBrowserLastInteractionMs(osGetTime());
    app_.SetBrowserDirty(true);
    return;
  }

  if (!app_.GetSelectedBook()) {
    app_.SetBrowserPageStart(0);
    app_.SetSelectedBook(app_.books[0]);
  } else {
    app_.SetBrowserPageStart(
        (app_.GetBookIndex(app_.GetSelectedBook()) / CurrentBrowserPageSize(app_)) *
        CurrentBrowserPageSize(app_));
  }
  g_marquee.Reset();
  app_.SetBrowserLastInteractionMs(osGetTime());
  browser_assets_pending_ = true;
}

void LibraryController::browser_nextpage() {
  const int page_size = CurrentBrowserPageSize(app_);
  if (app_.GetBrowserPageStart() + page_size < app_.BookCount()) {
    app_.SetBrowserPageStart(app_.GetBrowserPageStart() + page_size);
    app_.SetSelectedBook(app_.books[app_.GetBrowserPageStart()]);
    g_marquee.Reset();
    PrioritizeSelectedBookJobs(app_.GetSelectedBook());
    app_.SetBrowserLastInteractionMs(osGetTime());
    LoadVisibleBrowserCoverCaches();
    app_.SetBrowserDirty(true);
  }
}

void LibraryController::browser_prevpage() {
  const int page_size = CurrentBrowserPageSize(app_);
  if (app_.GetBrowserPageStart() >= page_size) {
    app_.SetBrowserPageStart(app_.GetBrowserPageStart() - page_size);
    app_.SetSelectedBook(
        app_.books[app_.GetBrowserPageStart() + page_size - 1]);
    g_marquee.Reset();
    PrioritizeSelectedBookJobs(app_.GetSelectedBook());
    app_.SetBrowserLastInteractionMs(osGetTime());
    LoadVisibleBrowserCoverCaches();
    app_.SetBrowserDirty(true);
  }
}

static int MeasureNoticeText(const char *text, void *ctx) {
  return static_cast<Text *>(ctx)->GetStringAdvance(text);
}

// Re-wraps the notice when its text changes and resets scroll and touch state
// so a stale press cannot close a freshly opened popup.
void LibraryController::EnsureNoticeWrapped(notice_queue::Kind kind,
                                            const std::string &text) {
  if (kind == notice_kind_ && text == notice_text_ && !notice_lines_.empty())
    return;
  notice_kind_ = kind;
  notice_text_ = text;
  app_.ts->SetStyle(TEXT_STYLE_BROWSER);
  app_.ts->SetPixelSize(11);
  notice_lines_ = notice_popup::Wrap(
      text, screen_dims::kBottomScreenWidthPx - 24 - 12 - 24, MeasureNoticeText,
      app_.ts.get());
  notice_scroll_.Reset((int)notice_lines_.size(),
                       notice_popup::kMaxVisibleRows);
  notice_touch_ = notice_popup::TouchState();
}

// Draws the current notice through the shared scrollable popup.
void LibraryController::DrawNotice(notice_queue::Kind kind,
                                   const std::string &text) {
  EnsureNoticeWrapped(kind, text);
  notice_popup::Draw(app_.ts.get(), notice_lines_, notice_scroll_);
}

void LibraryController::browser_draw(void) {
  // Boot may reopen a book without ever presenting the browser.
  if (browser_assets_pending_) {
    browser_assets_pending_ = false;
    PrioritizeSelectedBookJobs(app_.GetSelectedBook());
    LoadVisibleBrowserCoverCaches();
  }
  // save state
  int colorMode = app_.ts->GetColorMode();
  u16 *screen = app_.ts->GetScreen();
  int style = app_.ts->GetStyle();
  int savedPixelSize = app_.ts->pixelsize;

  app_.ts->SetStyle(TEXT_STYLE_BROWSER);
  // The splash stays unchanged while navigating or warming library covers.
  // Entering the browser from another view marks both screens dirty.
  if (app_.ts->screentop_dirty) {
    app_.ts->SetScreen(app_.ts->screentop);
    app_.ts->PrintSplash(app_.ts->screentop);
    char versionMsg[16];
    snprintf(versionMsg, sizeof(versionMsg), "v%s", VERSION);
    const int versionWidth =
        app_.ts->GetStringWidth(versionMsg, TEXT_STYLE_BROWSER);
    int versionX = (screen_dims::kTopScreenWidthPx - versionWidth) / 2;
    if (versionX < 0)
      versionX = 0;
    app_.ts->SetPixelSize(10);
    app_.ts->SetPen(versionX, 57);
    app_.ts->PrintString(versionMsg);
  }

  app_.ts->SetScreen(app_.ts->screenbottom);
  app_.DrawBottomGradientBackground();
  app_.ts->MarkScreenDirty(app_.ts->screenbottom);

  const BrowserViewMode view_mode = CurrentBrowserViewMode(app_);
  const int page_size = CurrentBrowserPageSize(app_);

  BrowserDrawContext ctx{app_.ts.get(), &app_.books, app_.GetSelectedBook(),
                         &app_.buttons, &app_.ReadingStats()};
  if (view_mode == BROWSER_VIEW_LIST)
    browser_list_view::DrawPage(ctx, g_marquee, app_.GetBrowserPageStart(),
                                page_size);
  else
    browser_grid_view::DrawPage(ctx, g_marquee, app_.GetBrowserPageStart());

  app_.ts->SetPixelSize(savedPixelSize);

  if (app_.IsBrowserInsideFolder())
    app_.buttonback.Draw(app_.ts->screenbottom, false);
  if (app_.GetBrowserPageStart() >= page_size)
    app_.buttonprev.Draw(app_.ts->screenbottom, false);
  if (app_.BookCount() > app_.GetBrowserPageStart() + page_size)
    app_.buttonnext.Draw(app_.ts->screenbottom, false);

  app_.buttonprefs.Draw(app_.ts->screenbottom, false);

  if (app_.BookCount() > page_size) {
    int currentPage = (app_.GetBrowserPageStart() / page_size) + 1;
    int totalPages = (app_.BookCount() + page_size - 1) / page_size;
    char pageMsg[32];
    snprintf(pageMsg, sizeof(pageMsg), "%d/%d", currentPage, totalPages);
    app_.ts->SetPixelSize(8);
    app_.ts->SetPen(112, screen_layout::kFooterY + 3);
    app_.ts->PrintString(pageMsg);
    app_.ts->SetPixelSize(savedPixelSize);
  }

  // Notices: modal box on the bottom screen until tapped or A/B.
  std::string notice;
  const notice_queue::Kind notice_kind = notice_queue::Current(&notice);
  if (notice_kind != notice_queue::kNone) {
    DrawNotice(notice_kind, notice);
    app_.ts->SetPixelSize(savedPixelSize);
  }

  app_.ts->SetColorMode(colorMode);
  app_.ts->SetScreen(screen);
  app_.ts->SetStyle(style);

  app_.SetBrowserDirty(false);
}

void LibraryController::browser_tick_marquee() {
  // The marquee repaints its strip from a background saved before the
  // notice was drawn, so it would paint over the modal box.
  if (notice_queue::HasPending())
    return;
  browser_grid_view::TickMarquee(app_.ts.get(), g_marquee);
}
