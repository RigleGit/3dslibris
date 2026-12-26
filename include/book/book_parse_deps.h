#pragma once

#include <string>

#include "book/book.h"
#include "formats/common/page_cache_utils.h"
#include "ui/text.h"
#include "shared/string_utils.h"

struct TextLayoutSnapshot {
  int pixel_size;
  int linespacing;
  int margin_left;
  int margin_right;
  int margin_top;
  int margin_bottom;
  std::string regular_font_path;

  TextLayoutSnapshot()
      : pixel_size(0), linespacing(0), margin_left(0), margin_right(0),
        margin_top(0), margin_bottom(0), regular_font_path("") {}
};

inline TextLayoutSnapshot CaptureTextLayoutSnapshot(Text *ts) {
  TextLayoutSnapshot snap;
  if (!ts)
    return snap;
  snap.pixel_size = (int)ts->GetPixelSize();
  snap.linespacing = ts->linespacing;
  snap.margin_left = (int)ts->margin.left;
  snap.margin_right = (int)ts->margin.right;
  snap.margin_top = (int)ts->margin.top;
  snap.margin_bottom = (int)ts->margin.bottom;
  snap.regular_font_path = ts->GetFontFile(TEXT_STYLE_REGULAR);
  return snap;
}

struct BookParseDeps {
  IStatusReporter *reporter;
  Text *ts;
  TextLayoutSnapshot layout;
  Prefs *prefs;
  std::string regular_font_path;
  int paragraph_spacing;
  int paragraph_indent;
  int orientation;

  BookParseDeps()
      : reporter(NULL), ts(NULL), layout(), prefs(NULL), regular_font_path(""),
        paragraph_spacing(0), paragraph_indent(0), orientation(0) {}
};

inline BookParseDeps BuildBookParseDeps(Book *book) {
  BookParseDeps deps;
  deps.reporter = book ? book->GetStatusReporter() : NULL;
  deps.ts = book ? book->GetText() : NULL;
  deps.layout = CaptureTextLayoutSnapshot(deps.ts);
  deps.prefs = book ? book->GetPrefs() : NULL;
  deps.regular_font_path =
      book && book->GetText()
          ? book->GetText()->GetFontFile(TEXT_STYLE_REGULAR)
          : "";
  deps.paragraph_spacing = book ? book->GetParagraphSpacing() : 0;
  deps.paragraph_indent = book ? book->GetParagraphIndent() : 0;
  deps.orientation = book ? book->GetOrientation() : 0;
  return deps;
}

// Fonts shipped with the app. They only change with a release, which can bump
// the cache version instead.
inline bool IsBundledFontFile(const std::string &name) {
  return name.compare(0, 10, "Liberation") == 0 ||
         name.compare(0, 14, "NotoNaskhArabi") == 0 ||
         name.compare(0, 14, "NotoSansHebrew") == 0 ||
         name.compare(0, 17, "DroidSansFallback") == 0;
}

// A user can replace a font file and keep its name, so its size counts too.
inline std::string FontFileIdentity(Text *text, const std::string &name) {
  std::string id = std::to_string(name.size()) + ":" + name;
  const size_t slash = name.find_last_of('/');
  if (!name.empty() &&
      !IsBundledFontFile(slash == std::string::npos ? name
                                                    : name.substr(slash + 1)))
    id += "#" + std::to_string(text->GetFontFileSize(name));
  return id;
}

// Parts of the page cache key shared by EPUB, FB2 and MOBI. A change here
// renames every cache on the reader's card, so they are all laid out again.
inline std::string PublisherCacheVariant(const Book *book) {
  std::string token =
      book && book->GetPublisherTextIndentEnabled() ? "i1" : "i0";
  token += book && book->GetPublisherBlockMarginsEnabled() ? ":m1" : ":m0";
  token += book && book->GetPublisherHorizontalMarginsEnabled() ? ":h1" : ":h0";
  return token;
}

inline std::string TextCacheVariant(const Book *book) {
  std::string token =
      std::string(":a") + (char)('0' + (book ? book->GetTextAlignMode() : 0));
  token += page_cache_utils::CompositionVariantToken(
      book ? book->GetHyphenationPatternName() : std::string());
  if (book && !book->GetEbookImagesEnabled())
    token += ":no-images";
  return token;
}

inline std::string CapturePageCacheFontIdentity(Text *text) {
  if (!text)
    return std::string();
  std::string names;
  for (unsigned style = 0; style < 9; ++style) {
    names += FontFileIdentity(text, text->GetFontFile((u8)style));
  }
  for (int index = 0; index < 8; ++index) {
    names += FontFileIdentity(text, text->GetFallbackFontFile(index));
  }
  return ":fonts1:" + std::to_string(Fnv1a64(names));
}
