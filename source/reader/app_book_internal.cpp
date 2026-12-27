/*
    3dslibris - app_book_internal.cpp
    Shared implementation of helpers used by both app_book.cpp and
    app_book_open.cpp. Previously these lived in app_book.cpp's
    anonymous namespace; moving them here lets OpenBook live in its
    own translation unit without duplicating ~250 lines of helper code.

    No behavior change — bodies are byte-identical to the originals.
*/

#include "formats/epub/epub_relayout_memo_utils.h"
#include "reader/app_book_internal.h"

#include "app/app.h"

#include <algorithm>
#include <map>
#include <stdio.h>
#include <string>
#include <vector>

#include "book/book.h"
#include "reader/book_page_nav.h"
#include "reader/book_switch_utils.h"
#include "shared/debug_log.h"
#include "shared/orientation_utils.h"
#include "shared/string_utils.h"
#include "settings/prefs.h"
#include "ui/text.h"
#include "ui/scoped_text_state.h"
#include "book/book_parser.h"
#include "formats/common/book_error.h"

namespace reader_internal {

namespace {
std::map<const Book *, OpenBookRelayoutState> saved_relayout_states;
}

void ClearSavedRelayoutState(const Book *book) {
  saved_relayout_states.erase(book);
}

const char *SafeBookName(Book *book) {
  if (!book)
    return "(null)";
  if (book->GetFileName() && *book->GetFileName())
    return book->GetFileName();
  if (book->GetTitle() && *book->GetTitle())
    return book->GetTitle();
  return "(untitled)";
}

std::list<int> CopyBookmarksAsInts(const std::list<u16> &bookmarks) {
  std::list<int> out;
  for (u16 bookmark : bookmarks)
    out.push_back((int)bookmark);
  return out;
}

void ApplyRemappedBookmarks(Book *book, const std::list<int> &bookmarks) {
  if (!book)
    return;
  std::list<u16> &dst = book->GetBookmarks();
  dst.clear();
  for (int bookmark : bookmarks)
    dst.push_back((u16)bookmark);
}

// Filename lines may be wider than the legacy 8-bit GetStringWidth result.
static int MeasureOpeningText(Text *ts, const std::string &text, u8 style) {
  const int saved_style = ts->GetStyle();
  ts->SetStyle(style);
  const int width = ts->GetStringAdvance(text.c_str());
  ts->SetStyle(saved_style);
  return width;
}

std::string EllipsizeToWidth(Text *ts, const std::string &text, int max_width,
                             u8 style) {
  if (!ts)
    return text;
  if (MeasureOpeningText(ts, text, style) <= max_width)
    return text;

  const char *ellipsis = "...";
  if (MeasureOpeningText(ts, ellipsis, style) > max_width)
    return std::string();

  for (size_t len = text.size(); len > 0;) {
    std::string candidate = text.substr(0, len);
    candidate += ellipsis;
    if (MeasureOpeningText(ts, candidate, style) <= max_width)
      return candidate;
    --len;
    while (len > 0 && ((unsigned char)text[len] & 0xC0) == 0x80)
      --len;
  }
  return std::string(ellipsis);
}

std::vector<std::string> BuildOpeningTitleLines(Text *ts, const char *name,
                                                int max_width, int max_lines,
                                                u8 style) {
  std::vector<std::string> lines;
  if (!ts || !name || !*name || max_lines <= 0)
    return lines;

  std::vector<std::string> tokens;
  std::string current_token;
  for (const char *p = name; *p; ++p) {
    const unsigned char c = (unsigned char)*p;
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      if (!current_token.empty()) {
        tokens.push_back(current_token);
        current_token.clear();
      }
    } else {
      current_token.push_back(*p);
    }
  }
  if (!current_token.empty())
    tokens.push_back(current_token);
  if (tokens.empty())
    return lines;

  std::string line;
  for (size_t i = 0; i < tokens.size(); ++i) {
    const std::string candidate =
        line.empty() ? tokens[i] : (line + " " + tokens[i]);
    if (MeasureOpeningText(ts, candidate, style) <= max_width) {
      line = candidate;
      continue;
    }

    if (line.empty()) {
      lines.push_back(EllipsizeToWidth(ts, tokens[i], max_width, style));
    } else {
      lines.push_back(line);
      line = tokens[i];
    }

    if ((int)lines.size() >= max_lines - 1 && i + 1 < tokens.size()) {
      std::string rest = line;
      for (size_t j = i + 1; j < tokens.size(); ++j) {
        if (!rest.empty())
          rest.push_back(' ');
        rest += tokens[j];
      }
      lines.push_back(EllipsizeToWidth(ts, Trim(rest), max_width, style));
      return lines;
    }
  }

  if (!line.empty() && (int)lines.size() < max_lines)
    lines.push_back(EllipsizeToWidth(ts, line, max_width, style));
  if ((int)lines.size() > max_lines)
    lines.resize((size_t)max_lines);
  return lines;
}

void ResetBookRenderState(App *app, bool clear_glyph_cache, const char *reason) {
  if (!app || !app->ts.get())
    return;
  if (clear_glyph_cache)
    app->ts->ClearCache();
  app->ts->MarkAllScreensDirty();
  app->RequestStatusRedraw();
  if (reason)
    DBG_LOG(app, reason);
}

bool ReuseParsedBook(App *app) {
  Book *selected = app ? app->GetSelectedBook() : NULL;
  if (!selected)
    return false;
  if (selected->IsCbz()) {
    selected->ResetCbzFailureState();
    selected->ResetCbzTransientViewState();
    DBG_LOG(app, "BOOK reopen: state reset complete");
  }
  app->SetCurrentBook(selected);
  if (app->GetMode() == AppMode::Browser) {
    if (orientation_utils::IsTurnedRight(app->reader_layout.orientation)) {
      // lcdSwap(); // Not used on 3DS, keep for parity with original flow.
    }
    app->ShowCurrentBookView();
  }
  ResetBookRenderState(app, true,
                       "OpenBook: reset text renderer state (reuse)");
  Book *current = app->GetCurrentBook();
  if (current->GetPosition() >= current->GetPageCount())
    current->SetPosition(current->GetPosition()); // past the end: last page
  book_nav::DrawPage(current, app->ts.get());
  return true;
}

OpenBookRelayoutState CaptureRelayoutState(Book *book, bool needs_relayout) {
  OpenBookRelayoutState state = {needs_relayout, 0, 0, std::list<int>()};
  if (!book)
    return state;
  const auto saved = saved_relayout_states.find(book);
  if (book->GetPageCount() == 0 && saved != saved_relayout_states.end())
    return saved->second;
  if (book->GetPageCount() == 0 && book->UsesTextLayoutSettings()) {
    // Not loaded, with a saved total: keep what was saved before opening can
    // clamp it to the new page count.
    const int total = book->GetLayoutPageCount();
    bool fits = total > book->GetPosition();
    for (u16 bookmark : book->GetBookmarks())
      fits = fits && bookmark < total;
    if (total > 0 && fits) {
      state.needs_relayout = true;
      state.old_page_count = total;
      state.old_position = book->GetPosition();
      state.old_bookmarks = CopyBookmarksAsInts(book->GetBookmarks());
      saved_relayout_states[book] = state;
      return state;
    }
  }
  if (!needs_relayout || book->GetPageCount() == 0)
    return state;

  state.old_page_count = book->GetPageCount();
  state.old_position = book->GetPosition();
  state.old_bookmarks = CopyBookmarksAsInts(book->GetBookmarks());
  saved_relayout_states[book] = state;
  // Its page numbers die with the old pages, and the MOBI line wrap fix lays
  // out again without a new layout revision.
  book->GetNavBackStack().Clear();
  book->Close();
  return state;
}

void DrawOpeningSplashImpl(App *app, unsigned spine_done, unsigned spine_total,
                           const char *label, bool draw_top) {
  Book *selected = app ? app->GetSelectedBook() : NULL;
  if (!app || !app->ts || !selected)
    return;

  // Controls artwork and opening progress use the portrait menu layout.
  // Keep it active until the reader presents the completed book.
  if (app->render_orientation != app->portrait_orientation)
    app->ApplyRenderOrientation(app->portrait_orientation);

  {
    const ScopedTextState saved_state(app->ts.get());
    app->ts->SetStyle(TEXT_STYLE_BROWSER);
    // The top artwork is static during an open; callers skip its costly
    // rescale between label changes.
    if (draw_top)
      app->ts->PrintSplash(app->ts->screentop);

    app->ts->SetScreen(app->ts->screenbottom);
    app->ts->ClearScreen();
    app->DrawBottomGradientBackground();
    const int line_width =
        std::max(1, app->ts->LogicalWidth() - 2 * kOpeningTitleMargin);
    const std::vector<std::string> label_lines = BuildOpeningTitleLines(
        app->ts.get(), label ? label : "opening book ...", line_width,
        kOpeningTitleMaxLines, TEXT_STYLE_BROWSER);
    for (size_t i = 0; i < label_lines.size(); ++i) {
      app->ts->SetPen(12, (u16)(28 + (int)i * kOpeningTitleLineHeight));
      app->ts->PrintString(label_lines[i].c_str());
    }
    const int label_extra =
        std::max(0, (int)label_lines.size() - 1) * kOpeningTitleLineHeight;

    const char *name = selected->GetFileName();
    if (!name || !*name)
      name = selected->GetTitle();
    if (name && *name) {
      std::vector<std::string> lines = BuildOpeningTitleLines(
          app->ts.get(), name,
          std::max(1, app->ts->LogicalWidth() - 2 * kOpeningTitleMargin),
          kOpeningTitleMaxLines, TEXT_STYLE_BROWSER);
      for (size_t i = 0; i < lines.size(); ++i) {
        app->ts->SetPen(
            12, (u16)(50 + label_extra + (int)i * kOpeningTitleLineHeight));
        app->ts->PrintString(lines[i].c_str());
      }
    }

    if (spine_total > 0) {
      unsigned pct = (unsigned)((u64)spine_done * 100u / spine_total);
      char progress[32];
      snprintf(progress, sizeof(progress), "%u / %u  (%u%%)", spine_done,
               spine_total, pct);
      app->ts->SetPen(12, (u16)(106 + label_extra));
      app->ts->PrintString(progress);
    }

  }

  if (app->ShouldAbortWork())
    return;
  if (app->ts->BlitToFramebuffer()) {
    gfxFlushBuffers();
    gfxSwapBuffers();
    // Synchronous parsing may report another spine before the main loop gets
    // its usual VBlank. Do not reuse the displayed buffer until this swap has
    // taken effect (libctru only provides double buffering).
    gspWaitForVBlank();
  }
}

void DrawOpeningSplash(App *app) { DrawOpeningSplashImpl(app, 0, 0); }

void ResetOpeningState(App *app) {
  if (!app)
    return;
  app->SetOpeningPending(false);
  app->SetOpeningBook(NULL);
  app->SetOpeningSessionId(0);
  app->SetOpeningNeedsRelayout(false);
  app->SetOpeningOldPageCount(0);
  app->SetOpeningOldPosition(0);
  app->MutableOpeningOldBookmarks().clear();
  app->SetOpeningRepeatsSettingsRow(false);
}

void DetachCurrentBookForSwitch(App *app, Book *next_book,
                                unsigned int next_session_id,
                                const char *reason) {
  if (!app)
    return;
  Book *current = app->GetCurrentBook();
  if (!ShouldCloseCurrentBookForSwitch(current, next_book))
    return;

  DBG_LOGF(app,
           "BOOK switch: close current session=%u current=%s next_session=%u next=%s reason=%s",
           app->GetCurrentBookSessionId(), SafeBookName(current),
           next_session_id, SafeBookName(next_book), reason ? reason : "");
  app->SetCurrentBook(NULL);
  app->SetCurrentBookSessionId(0);
  // Retained EPUB relayout results belong to the book being left.
  epub_relayout_memo::Clear();
  current->Close();
  DBG_LOGF(app, "BOOK switch: current closed current=%s", SafeBookName(current));
}

u8 OpenSelectedBook(App *app, unsigned int session_id) {
  Book *selected = app ? app->GetSelectedBook() : NULL;
  if (!selected)
    return 254;

  DetachCurrentBookForSwitch(app, selected, session_id, "sync-open");
  selected->SetOpenSessionId(session_id);
  DBG_LOG(app, "BOOK open path: synchronous");
  DBG_LOGF(app, "BOOK open begin session=%u book=%s", session_id,
           SafeBookName(selected));
  if (int err = book_parser::Open(selected)) {
    DBG_LOGF(app, "BOOK open fail session=%u rc=%d book=%s", session_id, err,
             SafeBookName(selected));
    app->PrintStatus(BookOpenErrorText(err).c_str());
    return (u8)err;
  }
  DBG_LOGF(app, "BOOK open success session=%u book=%s", session_id,
           SafeBookName(selected));
  return 0;
}

void CloseFailedOpenBook(App *app, Book *book, unsigned int session_id,
                         const char *reason) {
  if (!book)
    return;
  DBG_LOGF(app, "BOOK open cleanup: session=%u reason=%s pages=%d book=%s",
           session_id, reason ? reason : "", book->GetPageCount(),
           SafeBookName(book));
  book->Close();
}

void BackToLibrary(App *app) {
  app->SetMode(AppMode::Browser);
  app->SetBrowserDirty(true);
}

void AbandonOpen(App *app, Book *book, unsigned int session_id,
                 const char *reason) {
  CloseFailedOpenBook(app, book, session_id, reason);
  app->SetCurrentBook(nullptr);
  app->SetCurrentBookSessionId(0);
  BackToLibrary(app);
}

void LeaveSettingsBeforeOpen(App *app) {
  // The open pipeline switches to the reader only from the library.
  if (app && app->GetMode() == AppMode::Prefs)
    app->SetMode(AppMode::Browser);
}

void EnsureBookMode(App *app, const char *log_message) {
  if (!app || app->GetMode() != AppMode::Browser || app->ShouldAbortWork())
    return;
  if (orientation_utils::IsTurnedRight(app->reader_layout.orientation)) {
    // lcdSwap(); // Not used on 3DS, keep for parity with original flow.
  }
  app->ShowCurrentBookView();
  if (log_message)
    DBG_LOG(app, log_message);
}

} // namespace reader_internal
