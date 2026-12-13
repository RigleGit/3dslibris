#include "shared/sd_space_monitor.h"
#include "ui/notice_queue.h"
#include "shared/fixed_layout_perf.h"
/*
    3dslibris - main_loop_controller.cpp
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Summary:
    - Main loop controller for the 3DS port, driving the per-frame app update cycle.
    - Dispatches behavior by AppMode, including browser, reader, opening, prefs, and menus.
    - Handles applet suspend/resume flow, pending boot reopen, and browser warmup/background jobs.
    - Presents updated frames only when the UI has dirty content.
*/

#include "app/main_loop_controller.h"

#include <3ds.h>
#include <string>

#include "app/app.h"
#include "app/screen_idle_controller.h"
#include "book/book.h"
#include "shared/boot_trace.h"
#include "shared/debug_log.h"
#include "library/browser_warmup_utils.h"
#include "shared/debug_runtime_mode.h"
#include "shared/mcp_input_mailbox.h"
#include "shared/perf_turn.h"
#ifdef DSLIBRIS_DEBUG
#include <malloc.h>
#include <string.h>
#endif
#include "settings/prefs.h"

MainLoopController::MainLoopController(App &app) : app_(app) {}


#ifdef DSLIBRIS_PERF_TURN
namespace {
unsigned long long PerfUs(u64 ticks) {
  return ticks * 1000000ull / SYSCLOCK_ARM11;
}

// One unbuffered line per frame that drew or presented a book page.
void EmitPerfTurn(App &app, AppMode mode, u64 vblank_ticks, u64 frame_ticks) {
  perf_turn::Counters &c = perf_turn::C();
  static unsigned s_lines = 0;
  if (!(c.draws || (mode == AppMode::Book && c.t[perf_turn::kSwap])))
    return;
  Book *book = app.GetCurrentBook();
  char heap[48] = "";
  if ((s_lines++ % 25u) == 0u)
    snprintf(heap, sizeof(heap), " heap_used=%d heap_free=%d",
             (int)mallinfo().uordblks, (int)osGetMemRegionFree(MEMREGION_ALL));
  DBG_LOGF(&app,
           "PERF_TURN t=%llu pos=%d vb=%llu frame=%llu handle=%llu pump=%llu setpos=%llu "
           "draw=%llu begin=%llu tokens=%llu hl=%llu trim=%llu gmiss=%llu "
           "status=%llu blit=%llu flush=%llu swap=%llu draws=%u hit=%u miss=%u "
           "cvb=%llu cpb=%llu cvt=%llu cpt=%llu ft=%u readB=%llu resB=%llu%s",
           (unsigned long long)osGetTime(), book ? book->GetPosition() : -1,
           PerfUs(vblank_ticks),
           PerfUs(frame_ticks), PerfUs(c.t[perf_turn::kHandle]),
           PerfUs(c.t[perf_turn::kPump]), PerfUs(c.t[perf_turn::kSetPos]),
           PerfUs(c.t[perf_turn::kDraw]), PerfUs(c.t[perf_turn::kBegin]),
           PerfUs(c.t[perf_turn::kTokens]), PerfUs(c.t[perf_turn::kHighNum]),
           PerfUs(c.t[perf_turn::kTrim]), PerfUs(c.t[perf_turn::kGlyphMiss]),
           PerfUs(c.t[perf_turn::kStatus]), PerfUs(c.t[perf_turn::kBlit]),
           PerfUs(c.t[perf_turn::kFlush]), PerfUs(c.t[perf_turn::kSwap]),
           c.draws, c.glyph_hit, c.glyph_miss,
           PerfUs(c.t[perf_turn::kBlitConvBot]), PerfUs(c.t[perf_turn::kBlitCopyBot]),
           PerfUs(c.t[perf_turn::kBlitConvTop]), PerfUs(c.t[perf_turn::kBlitCopyTop]),
           c.ft_loads, c.read_bytes,
           c.resident_bytes, heap);
}
} // namespace
#endif

int MainLoopController::RunMainLoop()
{
#ifdef DSLIBRIS_DEBUG
  DBG_LOGF(&app_, "PERF schema=1 new3ds=%d homebrew=%d units=us pages=1-based memory=bytes",
           app_.IsNew3dsDevice() ? 1 : 0, app_.IsHomebrewEnvironment() ? 1 : 0);
  AppMode last_mode = app_.GetMode();
  int mode_log_budget = 64;
  int heap_log_countdown = 0;
  int lifecycle_log_budget = 32;
#endif
  auto handle_lifecycle_pause = [&]() -> bool {
    boot_trace::FlushAptHooks();
    if (app_.IsAppletExitRequested())
    {
      boot_trace::Boot("main loop exit requested");
      app_.SetMode(AppMode::Quit);
      return false;
    }
    if (app_.GetMode() == AppMode::Quit)
      return false;
    if (app_.IsAppletSuspended() || !aptIsActive())
    {
      boot_trace::Boot("main loop suspend begin");
#ifdef DSLIBRIS_DEBUG
      if (lifecycle_log_budget > 0)
      {
        DBG_LOGF(&app_, "MAIN lifecycle pause before frame mode=%d",
                 (int)app_.GetMode());
        lifecycle_log_budget--;
      }
#endif
      app_.HandleAppletSuspend();
      boot_trace::Boot("main loop suspend handled");
      svcSleepThread(1000000LL); // 1ms yield: aptMainLoop() may return briefly while HOME transitions
      return true;
    }
    app_.HandleAppletResume();
    boot_trace::FlushAptHooks();
    return false;
  };

  // Restore dimmed or switched-off screens on this thread before
  // aptMainLoop jumps to HOME. Doing it from the APT hook hung the app.
  auto run_apt_main_loop = []() {
    if (aptShouldJumpToHome())
      if (screen_idle::Controller *idle = screen_idle::Instance())
        idle->Restore();
    return aptMainLoop();
  };

  while (run_apt_main_loop())
  {
    if (app_.GetMode() != AppMode::Book)
      fixed_perf::ResetView();
    if (app_.GetMode() == AppMode::Quit)
    {
      // main() calls PrepareForShutdown, which owns the final save.
      return 0;
    }

    // Main loop runs until aptMainLoop returns false (app exit). Handle APT
    // suspend before touching GSP/HID so HOME transitions do not run another
    // frame of graphics/input work after the hook requests suspension.
    if (handle_lifecycle_pause())
      continue;

#ifdef DSLIBRIS_DEBUG
    if (lifecycle_log_budget > 0)
    {
      DBG_LOGF(&app_, "MAIN before vblank mode=%d", (int)app_.GetMode());
      lifecycle_log_budget--;
    }
#endif
#ifdef DSLIBRIS_PERF_TURN
    const u64 perf_vb_begin = perf_turn::Now();
#endif
    gspWaitForVBlank(); // Sync with display refresh to avoid tearing and control frame timing.
#ifdef DSLIBRIS_PERF_TURN
    const u64 perf_frame_begin = perf_turn::Now();
    const u64 perf_vb_ticks = perf_frame_begin - perf_vb_begin;
    memset(&perf_turn::C(), 0, sizeof(perf_turn::Counters));
#endif
#ifdef DSLIBRIS_DEBUG
    if (lifecycle_log_budget > 0)
    {
      DBG_LOGF(&app_, "MAIN after vblank mode=%d suspended=%u",
               (int)app_.GetMode(), app_.IsAppletSuspended() ? 1u : 0u);
      lifecycle_log_budget--;
    }
#endif
    if (handle_lifecycle_pause())
      continue;

#ifdef DSLIBRIS_DEBUG
    if (lifecycle_log_budget > 0)
    {
      DBG_LOGF(&app_, "MAIN before hid mode=%d", (int)app_.GetMode());
      lifecycle_log_budget--;
    }
#endif
    hidScanInput(); // Update input state for this frame, must be called before reading keys.
    touchPosition raw_touch = {};
    hidTouchRead(&raw_touch);
    u32 frame_keys_down = hidKeysDown();
    u32 frame_keys_held = hidKeysHeld();
#ifdef DSLIBRIS_DEBUG
    mcp_input::SetUserValue(0, (u32)app_.GetMode());
    mcp_input::Apply(frame_keys_down, frame_keys_held, raw_touch);
#endif
    const FrameInput raw_input(frame_keys_down, frame_keys_held,
                               (frame_keys_held & KEY_TOUCH) != 0,
                               (int)raw_touch.px, (int)raw_touch.py,
                               osGetTime());
    screen_idle::Controller *idle = screen_idle::Instance();
    const FrameInput input = idle ? idle->Filter(raw_input) : raw_input;
#ifdef DSLIBRIS_DEBUG
    if (lifecycle_log_budget > 0)
    {
      DBG_LOGF(&app_, "MAIN after hid mode=%d suspended=%u",
               (int)app_.GetMode(), app_.IsAppletSuspended() ? 1u : 0u);
      lifecycle_log_budget--;
    }
#endif
    if (handle_lifecycle_pause())
      continue;

    // A pending notice (SD card, release notes) holds the boot reopen until it is closed.
    if (app_.HasPendingBootReopen() && !notice_queue::HasPending())
    {
      boot_trace::Boot("main pending boot reopen begin");
      app_.SetPendingBootReopen(false);
      app_.OpenBook();
      boot_trace::Boot("main pending boot reopen done");
    }

#ifdef DSLIBRIS_DEBUG
    if (mode_log_budget > 0 && app_.GetMode() != last_mode)
    {
      app_.PrintStatus("MAIN mode transition");
      app_.PrintStatus(std::string("MAIN mode now=") +
                       std::to_string((int)app_.GetMode()));
      last_mode = app_.GetMode();
      mode_log_budget -= 2;
    }
#endif
    // Dispatch frame processing based on the current app mode, handling input and updates for each mode. After processing, present the frame if it was marked dirty.
    const AppMode input_mode = app_.GetMode();
#ifdef DSLIBRIS_DEBUG
    const uint64_t input_started_ms = osGetTime();
    uint64_t browser_input_ms = 0;
    uint64_t browser_warmup_ms = 0;
#endif
    bool perf_pumped;
    {
      PERF_TURN_SCOPE(kPump);
      perf_pumped = app_.PumpReaderPageCache(input);
    }
    if(perf_pumped) {
      app_.PresentIfDirty();
#ifdef DSLIBRIS_PERF_TURN
      EmitPerfTurn(app_, input_mode, perf_vb_ticks, perf_turn::Now() - perf_frame_begin);
#endif
      continue;
    }
    switch (app_.GetMode())
    {
    case AppMode::Book:
      {
        PERF_TURN_SCOPE(kHandle);
        app_.HandleEventInBook(input);
      }
      // Present the page and its HUD together. Painting the HUD first marks
      // the retained preview dirty before each pan and then gets erased by it.
      {
        PERF_TURN_SCOPE(kStatus);
        app_.UpdateStatus();
      }
      break;

    case AppMode::Opening:
      app_.UpdateStatus();
      app_.HandleEventInOpening(input);
      break;

    case AppMode::Browser:
      app_.browser_handleevent(input);
#ifdef DSLIBRIS_DEBUG
      browser_input_ms = osGetTime() - input_started_ms;
#endif
      if (app_.GetMode() != AppMode::Browser)
      {
        DBG_LOGF(&app_, "MAIN browser frame aborted after handleevent mode=%d",
                 (int)app_.GetMode());
        break;
      }
      if (!debug_runtime::BrowserWarmupDisabled())
        app_.TickBrowserWarmup();
#ifdef DSLIBRIS_DEBUG
      browser_warmup_ms = osGetTime() - input_started_ms - browser_input_ms;
#endif
      if (app_.GetMode() != AppMode::Browser)
      {
        DBG_LOGF(&app_, "MAIN browser frame aborted after warmup mode=%d",
                 (int)app_.GetMode());
        break;
      }
      if (app_.IsBrowserDirty())
        app_.browser_draw();
      else
        app_.browser_tick_marquee();
#ifdef DSLIBRIS_DEBUG
      if (--heap_log_countdown <= 0)
      {
        heap_log_countdown = 300; // ~5 seconds at 60fps
        app_.PrintStatus(std::string("MEM heap_free=") +
                         std::to_string((int)osGetMemRegionFree(MEMREGION_ALL)) +
                         " heap_used=" + std::to_string((int)mallinfo().uordblks));
      }
#endif
      break;

    case AppMode::Quit:
      // main() calls PrepareForShutdown, which owns the final save.
      return 0;

    case AppMode::Prefs:
      app_.PrefsHandleEvent(input);
      if (app_.GetMode() != AppMode::Prefs)
        break;
      if (app_.IsPrefsDirty())
        app_.PrefsDraw();
      break;

    case AppMode::PrefsFont:
    case AppMode::PrefsFontBold:
    case AppMode::PrefsFontItalic:
    case AppMode::PrefsFontBoldItalic:
      app_.RunFontMenuFrame(input);
      break;

    case AppMode::Bookmarks:
      app_.RunBookmarksMenuFrame(input);
      break;

    case AppMode::Chapters:
      app_.RunChaptersMenuFrame(input);
      break;

    case AppMode::ImageViewer:
      app_.RunImageViewerFrame(input);
      break;

    case AppMode::Search:
      app_.RunSearchFrame(input);
      break;

    case AppMode::LibraryPreload:
      app_.RunLibraryPreloadFrame(input);
      break;

    case AppMode::LibrarySearch:
      app_.RunLibrarySearchFrame(input);
      break;

    case AppMode::BookInfo:
      app_.RunBookInfoFrame(input);
      break;

    case AppMode::Stats:
      app_.RunStatsFrame(input);
      break;
    }

    if (app_.GetMode() == AppMode::Quit)
    {
      // main() calls PrepareForShutdown, which owns the final save.
      return 0;
    }

    app_.TickReadingStats(input);

    if (app_.GetMode() == AppMode::Browser && app_.IsBrowserDirty())
      app_.browser_draw();

    if (app_.GetMode() == AppMode::Browser &&
        app_.ShouldSkipNextBrowserPresent() && !app_.IsBrowserDirty() &&
        !app_.ts->HasDirtyScreens())
    {
      app_.ClearSkipNextBrowserPresent();
    }
    else
    {
      app_.PresentIfDirty();
    }
#ifdef DSLIBRIS_PERF_TURN
    EmitPerfTurn(app_, input_mode, perf_vb_ticks, perf_turn::Now() - perf_frame_begin);
    const uint64_t input_elapsed_ms = osGetTime() - input_started_ms;
    if (input_elapsed_ms >= 32 && input_mode == AppMode::Browser)
      DBG_LOGF(&app_, "TIMING: ui_frame mode=%d ms=%llu keys=%lu held=%lu browser_input_ms=%llu browser_warmup_ms=%llu browser_draw_present_ms=%llu",
               (int)input_mode, (unsigned long long)input_elapsed_ms,
               (unsigned long)input.keys_down, (unsigned long)input.keys_held,
               (unsigned long long)browser_input_ms,
               (unsigned long long)browser_warmup_ms,
               (unsigned long long)(input_elapsed_ms - browser_input_ms - browser_warmup_ms));
    else if (input_elapsed_ms >= 32)
      DBG_LOGF(&app_, "TIMING: ui_frame mode=%d ms=%llu keys=%lu held=%lu",
               (int)input_mode, (unsigned long long)input_elapsed_ms,
               (unsigned long)input.keys_down, (unsigned long)input.keys_held);
#endif

    // Present the input response before SD writes or non-preemptible jobs.
    const bool leaving_prefs = input_mode == AppMode::Prefs &&
                              app_.GetMode() != AppMode::Prefs;
    bool wrote_prefs = false;
    if (!app_.IsAppletSuspended() && aptIsActive() &&
        (leaving_prefs || (input.keys_down == 0 && input.keys_held == 0)))
      wrote_prefs = app_.prefs->FlushPendingWrite(leaving_prefs);
    if (!wrote_prefs && !app_.IsAppletSuspended() && aptIsActive() &&
        input.keys_down == 0 && input.keys_held == 0)
      app_.FlushReadingStats(false);
    if (!wrote_prefs && app_.GetMode() == AppMode::Browser &&
        input.keys_down == 0 && input.keys_held == 0 &&
        !debug_runtime::BrowserWarmupDisabled() &&
        !app_.IsAppletSuspended() && aptIsActive() &&
        browser_warmup_utils::IsBrowserWarmupIdle(
            osGetTime(), app_.GetBrowserLastInteractionMs(),
            app_.IsBrowserWaitingInputRelease()))
      app_.ProcessJobs(3);
    // Idle-only glyph prewarm; also resets itself outside book mode.
    app_.TickReaderGlyphPrewarm(input);
    fixed_perf::Flush(&app_);
  }
  fixed_perf::Flush(&app_);
  // PrepareForShutdown persists before releasing the current book.
  return 0;
}
