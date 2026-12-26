/*
    3dslibris - paged_list_menu.cpp
    New shared menu module for the 3DS port by Rigle.

    Summary:
    - Generic paged list renderer and input handler for index/bookmarks.
    - Unified footer button layout and touch routing with robust candidates.
    - Activation/back/navigation hooks reused by specialized menu types.
*/

#include "menus/paged_list_menu.h"

#include <algorithm>
#include <stdio.h>

#include "book/book.h"
#include "book/book_renderer.h"
#include "ui/button.h"
#include "ui/button_text_layout.h"
#include "shared/text_wrap_utils.h"
#include "ui/gradient_utils.h"
#include "shared/debug_log.h"
#include "book/page.h"
#include "shared/orientation_utils.h"
#include "ui/touch_utils.h"
#include "ui/scoped_text_state.h"

namespace {

static const int LIST_HEADER_X = 6;
static const int LIST_HEADER_Y = 14;
static const int LIST_ROW_X = 5;
static const int LIST_ROW_Y0 = 24;
// Rows end above the footer buttons; the page indicator lives in the header.
static const int LIST_ROWS_BOTTOM = 288;
static const int LIST_ROW_W = 230;
static const int LIST_ROW_H = 34;
static const int LIST_ROW_GAP = 2;
static const int LIST_FOOTER_Y = 292;

static u16 ClampPageTarget(u16 target_page, u16 page_count) {
  if (page_count == 0)
    return 0;
  const u16 last_page = (u16)(page_count - 1);
  return target_page > last_page ? last_page : target_page;
}

} // namespace

PagedListMenu::PagedListMenu(const PagedListMenuContext &context,
                             const char *title)
    : Menu(context.base), context_(context) {
  current_book_ = nullptr;
  pagesize = 7;
  header_title = title ? title : "";
  wait_input_release = false;
  wait_input_release_started_ms = 0;
}

PagedListMenu::~PagedListMenu() {
  for (auto button : buttons) {
    delete button;
  }
  buttons.clear();
}

void PagedListMenu::LayoutFooterButtons() {
  buttonprev->Move(6, LIST_FOOTER_Y);
  buttonprev->Resize(68, 22);
  buttonprev->Label("prev");

  buttonprefs->Move(86, LIST_FOOTER_Y);
  buttonprefs->Resize(68, 22);
  buttonprefs->Label("back");

  buttonnext->Move(166, LIST_FOOTER_Y);
  buttonnext->Resize(68, 22);
  buttonnext->Label("next");
}

void PagedListMenu::Init() {
  for (auto button : buttons) {
    delete button;
  }
  buttons.clear();
  target_pages.clear();

  current_book_ = context_.GetCurrentBook();
  if (!current_book_) {
    DBG_LOGF(status_reporter, "LIST init skipped title=%s app=%p book=%p",
             header_title.c_str(), (void *)app, (void *)current_book_);
    dirty = true;
    return;
  }

  std::vector<std::string> labels;
  std::vector<u16> pages;
  BuildEntries(current_book_, ts, labels, pages);

  size_t count = std::min(labels.size(), pages.size());
  target_pages.reserve(count);
  int line_height = 14, ascent = 11, descent = 3;
  int saved_style = 0;
  if (ts) {
    saved_style = ts->GetStyle();
    ts->SetStyle(TEXT_STYLE_BROWSER);
    line_height = ts->GetHeight();
    ascent = ts->GetAscent();
    descent = ts->GetDescent();
  }
  for (size_t i = 0; i < count; i++) {
    Button *b = new Button(ts);
    b->Init();
    b->Resize(LIST_ROW_W, LIST_ROW_H);
    std::string line1 = labels[i];
    std::string line2;
    std::string line3;
    size_t nl1 = line1.find('\n');
    if (nl1 != std::string::npos) {
      std::string rest = line1.substr(nl1 + 1);
      line1 = line1.substr(0, nl1);
      size_t nl2 = rest.find('\n');
      if (nl2 != std::string::npos) {
        line2 = rest.substr(0, nl2);
        line3 = rest.substr(nl2 + 1);
      } else {
        line2 = rest;
      }
    }
    b->SetLabel1(line1);
    b->SetLabel2(line2);
    b->SetLabel3(line3);

    // Labels wrap inside the row and the row grows to hold every line.
    b->SetWrap(true);
    b->SetIndent(EntryIndent(i));
    const int lines = b->WrappedLineCount(LIST_ROW_W);
    int button_height = button_text_layout::HeightForLines(
        lines, line_height, ascent, descent, LIST_ROW_H);
    if (button_height > LIST_ROWS_BOTTOM - LIST_ROW_Y0)
      button_height = LIST_ROWS_BOTTOM - LIST_ROW_Y0; // text shrinks to fit
    b->Resize(LIST_ROW_W, button_height);
    buttons.push_back(b);
    target_pages.push_back(pages[i]);
  }

  if (ts)
    ts->SetStyle(saved_style);

  // Pages hold as many rows as fit by cumulative height.
  std::vector<int> heights;
  heights.reserve(buttons.size());
  for (size_t i = 0; i < buttons.size(); i++)
    heights.push_back(buttons[i]->GetHeight());
  std::vector<int> sizes, ys;
  text_wrap_utils::LayoutRows(heights.data(), (int)heights.size(), LIST_ROW_Y0,
                              LIST_ROWS_BOTTOM, LIST_ROW_GAP, &sizes, &ys);
  page_sizes.clear();
  for (size_t p = 0; p < sizes.size(); p++)
    page_sizes.push_back((u16)sizes[p]);
  for (size_t i = 0; i < buttons.size(); i++)
    buttons[i]->Move(LIST_ROW_X, (u16)ys[i]);

  selected = 0;
  page = 0;
  UpdatePageSize();
  // Avoid immediate accidental activation from the touch/key used to open menu.
  wait_input_release = true;
  wait_input_release_started_ms = osGetTime();
  dirty = true;
  DBG_LOGF(status_reporter, "LIST init title=%s entries=%u pages=%u book=%p",
           header_title.c_str(), (unsigned)buttons.size(),
           (unsigned)GetPageCount(), (void *)current_book_);
}

void PagedListMenu::Draw() {
#ifdef DSLIBRIS_DEBUG
  static int s_list_draw_begin_budget = 24;
  if (status_reporter && s_list_draw_begin_budget > 0) {
    const u16 before0 = ts->screenbottom[0];
    const u16 before1 =
        ts->screenbottom[(size_t)10 * (size_t)ts->display.height + 10];
    DBG_LOGF(status_reporter,
             "LIST draw begin title=%s dirty=%d page=%u sel=%u before0=%04x before1=%04x",
             header_title.c_str(), dirty ? 1 : 0, (unsigned)GetCurrentPage(),
             (unsigned)selected, (unsigned)before0, (unsigned)before1);
    s_list_draw_begin_budget--;
  }
#endif
  int savedColorMode = ts->GetColorMode();
  ts->SetScreen(ts->screenbottom);
  ts->ClearScreen();
  gradient_utils::DrawToScreen(ts, color_mode ? (int)*color_mode : 0,
                               ts->screenbottom, 320);

  ts->SetPen(LIST_HEADER_X, LIST_HEADER_Y);
  ts->PrintString(header_title.c_str());

  u16 start = GetPageStart(page);
  u16 end = (u16)std::min(buttons.size(), (size_t)(start + GetPageSize(page)));
#ifdef DSLIBRIS_DEBUG
  static int s_draw_trace_budget = 48;
  if (s_draw_trace_budget > 0) {
    DBG_LOGF(status_reporter,
             "LIST draw title=%s entries=%u page=%u/%u sel=%u range=[%u,%u)",
             header_title.c_str(), (unsigned)buttons.size(),
             (unsigned)GetCurrentPage(), (unsigned)GetPageCount(),
             (unsigned)selected, (unsigned)start, (unsigned)end);
    s_draw_trace_budget--;
  }
#endif
  for (u16 i = start; i < end; i++) {
    buttons[i]->Draw(i == selected);
  }

  // The page indicator sits in the header, right-aligned, so it never shares
  // space with the rows.
  char label[32];
  u16 total_pages = page_sizes.empty() ? GetPageCount() : (u16)page_sizes.size();
  snprintf(label, sizeof(label), "Pg %d/%d", GetCurrentPage(), total_pages);
  {
    const ScopedTextState saved_state(ts);
    ts->SetAutoWrapEnabled(false);
    ts->margin.right = 0;
    ts->SetPen(std::max(LIST_HEADER_X, LIST_ROW_X + LIST_ROW_W - ts->GetStringAdvance(label)),
               LIST_HEADER_Y);
    ts->PrintString(label);
  }

  LayoutFooterButtons();
  if (page > 0)
    buttonprev->Draw();
  buttonprefs->Draw();
  if (page < GetPageCount() - 1)
    buttonnext->Draw();

  ts->SetColorMode(savedColorMode);
  dirty = false;
#ifdef DSLIBRIS_DEBUG
  static int s_list_draw_end_budget = 24;
  if (s_list_draw_end_budget > 0) {
    const u16 after0 = ts->screenbottom[0];
    const u16 after1 =
        ts->screenbottom[(size_t)10 * (size_t)ts->display.height + 10];
    DBG_LOGF(status_reporter,
             "LIST draw end title=%s dirty=%d page=%u sel=%u after0=%04x after1=%04x",
             header_title.c_str(), dirty ? 1 : 0, (unsigned)GetCurrentPage(),
             (unsigned)selected, (unsigned)after0, (unsigned)after1);
    s_list_draw_end_budget--;
  }
#endif
}

void PagedListMenu::HandleInput(const FrameInput &input) {
  const u32 keys = input.keys_down;
  const KeyMap &key = context_.keys;
  const u32 release_mask = KEY_TOUCH | key.a | key.b | key.start | key.select |
                           key.dup | key.ddown | key.dleft | key.dright |
                           key.up | key.down | key.left | key.right | key.l |
                           key.r | key.zl | key.zr;
  if (wait_input_release) {
    const u32 held = input.keys_held & release_mask;
    if (held) {
      // Some devices can report sticky held bits after view transitions.
      // Do not deadlock this menu waiting forever for a perfect release.
      const u64 elapsed = input.timestamp_ms - wait_input_release_started_ms;
#ifdef DSLIBRIS_DEBUG
      static int s_wait_trace_budget = 32;
      if (status_reporter && s_wait_trace_budget > 0) {
        DBG_LOGF(status_reporter,
                 "LIST waiting title=%s held=0x%08lx elapsed=%llums",
                 header_title.c_str(), (unsigned long)held,
                 (unsigned long long)elapsed);
        s_wait_trace_budget--;
      }
#endif
      if (elapsed < 300)
        return;
      if (status_reporter) {
        DBG_LOGF(status_reporter,
                 "LIST release-timeout title=%s held=0x%08lx elapsed=%llums",
                 header_title.c_str(), (unsigned long)held,
                 (unsigned long long)elapsed);
      }
    }
    if (status_reporter) {
      DBG_LOGF(status_reporter, "LIST release-ok title=%s held=0x%08lx",
               header_title.c_str(), (unsigned long)held);
    }
    wait_input_release = false;
    wait_input_release_started_ms = 0;
    return;
  }

  const u32 non_touch_keys = keys & ~KEY_TOUCH;
  const bool turned_right = orientation_utils::IsTurnedRight(ts->GetOrientation());
  const u32 list_next_keys = turned_right
      ? key.dup | key.dright | key.up | key.right
      : key.ddown | key.dleft | key.down | key.left;
  const u32 list_prev_keys = turned_right
      ? key.ddown | key.dleft | key.down | key.left
      : key.dup | key.dright | key.up | key.right;
  // Context keys are captured before saved handedness is loaded.
  const u32 next_page_key = turned_right ? key.l : key.r;
  const u32 previous_page_key = turned_right ? key.r : key.l;
#ifdef DSLIBRIS_DEBUG
  static int s_input_trace_budget = 128;
  if (status_reporter && s_input_trace_budget > 0 &&
      (keys != 0 || input.keys_held != 0)) {
    DBG_LOGF(status_reporter,
             "LIST input title=%s keys=0x%08lx non_touch=0x%08lx held=0x%08lx sel=%u/%u page=%u/%u dirty=%d wait=%d",
             header_title.c_str(), (unsigned long)keys,
             (unsigned long)non_touch_keys, (unsigned long)input.keys_held,
             (unsigned)selected, (unsigned)buttons.size(),
             (unsigned)GetCurrentPage(), (unsigned)GetPageCount(),
             dirty ? 1 : 0, wait_input_release ? 1 : 0);
    s_input_trace_budget--;
  }
#endif

  if (non_touch_keys & key.a) {
    ActivateSelected();
  } else if (non_touch_keys & (key.b | key.start | key.select)) {
    Back();
  } else if (non_touch_keys & list_next_keys) {
    SelectNext();
  } else if (non_touch_keys & list_prev_keys) {
    SelectPrevious();
  } else if (non_touch_keys & next_page_key) {
    NextPage();
  } else if (non_touch_keys & previous_page_key) {
    PreviousPage();
  } else if (keys & KEY_TOUCH) {
    HandleTouchInput(input);
  }
}

void PagedListMenu::SelectNext() {
  if (buttons.empty())
    return;
  if ((size_t)selected + 1 < buttons.size()) {
    selected++;
    page = GetPageForIndex(selected);
    UpdatePageSize();
    dirty = true;
#ifdef DSLIBRIS_DEBUG
    if (status_reporter) {
      DBG_LOGF(status_reporter, "LIST nav title=%s action=next sel=%u page=%u",
               header_title.c_str(), (unsigned)selected,
               (unsigned)GetCurrentPage());
    }
#endif
  }
}

void PagedListMenu::SelectPrevious() {
  if (buttons.empty())
    return;
  if (selected > 0) {
    selected--;
    page = GetPageForIndex(selected);
    UpdatePageSize();
    dirty = true;
#ifdef DSLIBRIS_DEBUG
    if (status_reporter) {
      DBG_LOGF(status_reporter, "LIST nav title=%s action=prev sel=%u page=%u",
               header_title.c_str(), (unsigned)selected,
               (unsigned)GetCurrentPage());
    }
#endif
  }
}

void PagedListMenu::NextPage() {
  if (buttons.empty())
    return;
  if (page < GetPageCount() - 1) {
    page++;
    UpdatePageSize();
    u16 next_selected = GetPageStart(page);
    selected = (next_selected < buttons.size()) ? next_selected
                                                : (u16)(buttons.size() - 1);
    dirty = true;
#ifdef DSLIBRIS_DEBUG
    if (status_reporter) {
      DBG_LOGF(status_reporter,
               "LIST nav title=%s action=next_page sel=%u page=%u",
               header_title.c_str(), (unsigned)selected,
               (unsigned)GetCurrentPage());
    }
#endif
  }
}

void PagedListMenu::PreviousPage() {
  if (buttons.empty())
    return;
  if (page > 0) {
    page--;
    UpdatePageSize();
    selected = GetPageStart(page);
    dirty = true;
#ifdef DSLIBRIS_DEBUG
    if (status_reporter) {
      DBG_LOGF(status_reporter,
               "LIST nav title=%s action=prev_page sel=%u page=%u",
               header_title.c_str(), (unsigned)selected,
               (unsigned)GetCurrentPage());
    }
#endif
  }
}

void PagedListMenu::ActivateSelected() {
  Book *book = current_book_;
  if (!book || buttons.empty() || selected >= target_pages.size()) {
    DBG_LOGF(status_reporter,
             "LIST activate skipped title=%s book=%p buttons=%u sel=%u targets=%u",
             header_title.c_str(), (void *)book, (unsigned)buttons.size(),
             (unsigned)selected, (unsigned)target_pages.size());
    return;
  }

  u16 target_page = target_pages[selected];
  const bool resolved = ResolveTargetPage(selected, &target_page);
  if (!resolved)
    return; // A cooperative target resolver may still be reading its pages.

  DBG_LOGF(status_reporter, "LIST activate title=%s sel=%u target=%u cur=%u",
           header_title.c_str(), (unsigned)selected, (unsigned)target_page,
           (unsigned)book->GetPosition());
  const u16 page_count = book->GetPageCount();
  if (page_count == 0)
    return;
  const u16 unclamped_target = target_page;
  target_page = ClampPageTarget(target_page, page_count);
  DBG_LOGF(status_reporter, "LIST target title=%s raw=%u clamped=%u page_count=%u",
           header_title.c_str(), (unsigned)unclamped_target,
           (unsigned)target_page, (unsigned)page_count);
  const bool page_changed = target_page != book->GetPosition();
  // Chapter/bookmark jumps are undoable with the reader's back action.
  if (!book->IsFixedLayout() && page_changed)
    book->GetNavBackStack().Push((u16)book->GetPosition());
  book->SetPosition(target_page);
  if (book->IsFixedLayout() && page_changed)
    book_renderer::ResetFixedLayoutViewportForNavigation(book);
  context_.ShowCurrentBookView();
  book_renderer::DrawCurrentView(book, ts);
  context_.RequestStatusRedraw();
}

bool PagedListMenu::ResolveTargetPage(u16 index, u16 *page_out) {
  if (!page_out)
    return false;
  if (index >= target_pages.size())
    return false;
  *page_out = target_pages[index];
  return true;
}

u16 PagedListMenu::GetPageStart(u16 page_index) const {
  u16 start = 0;
  for (u16 i = 0; i < page_index && i < page_sizes.size(); i++)
    start += page_sizes[i];
  return start;
}

u16 PagedListMenu::GetPageSize(u16 page_index) const {
  if (page_index < page_sizes.size())
    return page_sizes[page_index];
  return pagesize;
}

u16 PagedListMenu::GetPageForIndex(u16 index) const {
  u16 start = 0;
  for (u16 i = 0; i < page_sizes.size(); i++) {
    if (index < start + page_sizes[i])
      return i;
    start += page_sizes[i];
  }
  return 0;
}

void PagedListMenu::UpdatePageSize() {
  if (page < page_sizes.size())
    pagesize = page_sizes[page];
}

u16 PagedListMenu::GetCurrentPage() const {
  return page + 1;
}

u16 PagedListMenu::GetPageCount() const {
  if (!page_sizes.empty())
    return (u16)page_sizes.size();
  return Menu::GetPageCount();
}

void PagedListMenu::SelectItem(u16 index) {
  if (index >= buttons.size())
    return;
  selected = index;
  page = GetPageForIndex(index);
  UpdatePageSize();
  dirty = true;
}

void PagedListMenu::Back() {
  if (current_book_)
    current_book_->CancelReflowPageRequest();
  const bool from_book_settings = context_.IsBookSettingsContext();
  DBG_LOGF(status_reporter, "LIST back title=%s from_book_ctx=%d",
           header_title.c_str(), from_book_settings ? 1 : 0);
  if (from_book_settings) {
    context_.ShowSettingsView(true);
    return;
  }

  context_.ShowCurrentBookView();
  if (current_book_) {
    book_renderer::DrawCurrentView(current_book_, ts);
  }
  context_.RequestStatusRedraw();
}

void PagedListMenu::HandleTouchInput(const FrameInput &input) {
  LayoutFooterButtons();
  TouchCandidates candidates;
  touch::BuildCandidates(context_.MapTouch(input), &candidates);
  DBG_LOGF(status_reporter, "LIST touch title=%s c0=(%d,%d)",
           header_title.c_str(),
           candidates.points[0].x, candidates.points[0].y);

  int footerX = -1;
  touch::FirstXInBottomBand(candidates, 284, &footerX);

  if (!buttons.empty()) {
    for (int i = 0; i < TouchCandidates::kCount; i++) {
      int x = candidates.points[i].x;
      int y = candidates.points[i].y;
      u16 page_start = GetPageStart(page);
      u16 page_end = page_start + GetPageSize(page);
      for (u16 idx = page_start; idx < page_end; idx++) {
        if (buttons[idx]->EnclosesPoint((u16)x, (u16)y)) {
          selected = idx;
          ActivateSelected();
          return;
        }
      }
    }
  }

  if (touch::HitsButton(candidates, buttonprefs, 4)) {
    DBG_LOGF(status_reporter, "LIST touch footer=back title=%s",
             header_title.c_str());
    Back();
    return;
  }
  if (touch::HitsButton(candidates, buttonnext, 4)) {
    DBG_LOGF(status_reporter, "LIST touch footer=next title=%s",
             header_title.c_str());
    NextPage();
    return;
  }
  if (touch::HitsButton(candidates, buttonprev, 4)) {
    DBG_LOGF(status_reporter, "LIST touch footer=prev title=%s",
             header_title.c_str());
    PreviousPage();
    return;
  }
  if (footerX >= 0) {
    if (footerX < 80) {
      PreviousPage();
    } else if (footerX < 160) {
      Back();
    } else {
      NextPage();
    }
  DBG_LOGF(status_reporter, "LIST touch footer-band title=%s x=%d",
           header_title.c_str(), footerX);
    return;
  }

  if (!buttons.empty()) {
    u16 start = GetPageStart(page);
    u16 end = (u16)std::min(buttons.size(), (size_t)(start + GetPageSize(page)));
    for (u16 i = start; i < end; i++) {
      if (touch::HitsButton(candidates, buttons[i], 4)) {
        selected = i;
        DBG_LOGF(status_reporter, "LIST touch button-hit title=%s sel=%u",
                 header_title.c_str(), (unsigned)selected);
        ActivateSelected();
        return;
      }
    }
  }
  DBG_LOGF(status_reporter, "LIST touch no-hit title=%s",
           header_title.c_str());
}
