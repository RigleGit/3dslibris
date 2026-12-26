/*
    3dslibris - bookmark_menu.cpp
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Summary:
    - Builds paged bookmark entries from the current book.
    - Normalizes labels and maps each row to target page numbers.
*/

#include "menus/bookmark_menu.h"

#include <stdio.h>

#include "book/book.h"
#include "ui/text.h"
#include "book/page.h"
#include "formats/common/page_text_extract_utils.h"
#include "shared/string_utils.h"
#include "shared/text_token_constants.h"
#include "shared/text_unicode_utils.h"

namespace {

static std::string SanitizePreviewText(const std::string &in) {
  std::string out;
  out.reserve(in.size());
  bool prev_space = true;

  for (size_t i = 0; i < in.size();) {
    unsigned char ch = in[i];

    // Normalize smart quotes (E2 80 xx) to ASCII, strip ™ (E2 84 xx)
    if (ch == 0xE2 && i + 2 < in.size()) {
      unsigned char b2 = in[i + 1];
      unsigned char b3 = in[i + 2];

      if (b2 == 0x80) {
        // U+2018/U+2019/U+201B → ASCII '
        if (b3 == 0x98 || b3 == 0x99 || b3 == 0x9B) {
          out.push_back('\'');
          prev_space = false;
          i += 3;
          continue;
        }
        // U+201C/U+201D/U+201E/U+201F → ASCII "
        if (b3 == 0x9C || b3 == 0x9D || b3 == 0x9E || b3 == 0x9F) {
          out.push_back('"');
          prev_space = false;
          i += 3;
          continue;
        }
        // Dashes (U+2010..U+2015) and ellipsis (U+2026) → space
        if ((b3 >= 0x90 && b3 <= 0x95) || b3 == 0xA6) {
          if (!prev_space && !out.empty()) {
            out.push_back(' ');
            prev_space = true;
          }
          i += 3;
          continue;
        }
      }

      if (b2 == 0x84) {
        i += 3;
        continue;
      }
    }

    if (ch < 0x20 || ch == 0x7F) {
      if (!prev_space && !out.empty()) {
        out.push_back(' ');
        prev_space = true;
      }
      i++;
      continue;
    }

    if (isspace(ch)) {
      if (!prev_space && !out.empty()) {
        out.push_back(' ');
        prev_space = true;
      }
      i++;
      continue;
    }

    out.push_back(in[i]);
    prev_space = false;
    i++;
  }

  return Trim(out);
}

static std::string ExtractPagePreview(Page *page, size_t max_chars) {
  return SanitizePreviewText(
      page_text_extract_utils::ExtractPreviewText(page, max_chars));
}

static std::vector<std::string> WrapTextToLines(Text *ts,
                                                const std::string &text,
                                                int max_width,
                                                int max_lines) {
  std::vector<std::string> lines;
  std::string remaining = Trim(text);
  const int style = TEXT_STYLE_BROWSER;

  while (!remaining.empty() && (int)lines.size() < max_lines) {
    u8 chars_fit =
        ts->GetCharCountInsideWidth(remaining.c_str(), style, (u8)max_width);
    if (chars_fit == 0)
      chars_fit = 1;

    size_t bytes =
        text_unicode_utils::Utf8BytesForDisplayChars(remaining.c_str(), chars_fit);
    if (bytes == 0)
      bytes = 1;
    if (bytes > remaining.size())
      bytes = remaining.size();

    std::string line_text = remaining.substr(0, bytes);

    if ((int)lines.size() == max_lines - 1 && bytes < remaining.size()) {
      if (chars_fit > 4) {
        size_t text_bytes = text_unicode_utils::Utf8BytesForDisplayChars(
            remaining.c_str(), chars_fit - 3);
        if (text_bytes == 0)
          text_bytes = 1;
        line_text = remaining.substr(0, text_bytes) + "...";
      }
    }

    lines.push_back(line_text);
    remaining = remaining.substr(bytes);
  }

  return lines;
}

}

BookmarkMenu::BookmarkMenu(App *_app) : PagedListMenu(_app, "bookmarks") {}

BookmarkMenu::~BookmarkMenu() {}

void BookmarkMenu::BuildEntries(Book *book, Text *text,
                                std::vector<std::string> &labels,
                                std::vector<u16> &pages) {
  if (!book)
    return;

  preview_pages_.clear();
  preview_ready_.clear();
  std::list<u16> &bookmarks = book->GetBookmarks();
  labels.reserve(bookmarks.size());
  pages.reserve(bookmarks.size());

  // Matches the list row's text width so wrapped rows keep these exact lines.
  const int kPreviewWidth = 210;
  const int kMaxPreviewLines = 2;
  const size_t kPreviewChars = 120;

  for (auto pg : bookmarks) {
    char label[64];
    snprintf(label, sizeof(label), "Page %d", pg + 1);
    std::string full_label = label;

    preview_pages_.push_back(pg);
    preview_ready_.push_back(false);
    if (book->HasReflowPageCache()) {
      // The no-break space keeps the third line so the row does not resize when
      // the preview arrives.
      labels.push_back(full_label + "\nloading preview...\n\xC2\xA0");
      pages.push_back(pg);
      continue;
    }
    Page *page = pg < book->GetPageCount() ? book->GetPage(pg) : nullptr;
    if (page) {
      std::string preview = ExtractPagePreview(page, kPreviewChars);
      if (!preview.empty()) {
        std::vector<std::string> lines = WrapTextToLines(
            text, preview, kPreviewWidth, kMaxPreviewLines);
        for (const auto &line : lines) {
          full_label += "\n" + line;
        }
      }
    }

    labels.push_back(full_label);
    pages.push_back(pg);
  }
}

void BookmarkMenu::Draw() {
  Book *book = current_book_;
  if (book && book->HasReflowPageCache()) {
    const unsigned start = GetPageStart(page);
    const unsigned end =
        std::min((unsigned)preview_pages_.size(), start + GetPageSize(page));
    for (unsigned i = start; i < end; ++i) {
      if (preview_ready_[i])
        continue;
      const unsigned target = preview_pages_[i];
      if (target >= book->GetPageCount()) {
        preview_ready_[i] = true;
        continue;
      }
      if (!book->IsReflowPageReady(target)) {
        book->RequestReflowPage(target);
        break;
      }
      const std::string text = ExtractPagePreview(book->GetPage(target), 120);
      const auto lines = WrapTextToLines(ts, text, 210, 2);
      buttons[i]->SetLabel2(lines.empty() ? "" : lines[0]);
      buttons[i]->SetLabel3(lines.size() < 2 ? "" : lines[1]);
      preview_ready_[i] = true;
    }
  }
  PagedListMenu::Draw();
}
