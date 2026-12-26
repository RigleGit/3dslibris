/*
    3dslibris - prefs.cpp
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Changes by Rigle (summary):
    - Persist and restore 3DS-specific options (color mode, orientation, fonts).
    - Clamp legacy margin values to sensible 3DS screen bounds.
    - Keep per-book reading progress and bookmark state in PREFSPATH.
*/

#include "settings/prefs.h"
#include "settings/prefs_file_utils.h"
#include <cerrno>
#include <cstdarg>
#include <cstdio>

#include "3ds.h"
#include "app/app.h"
#include "shared/debug_log.h"
#include "shared/sd_space_monitor.h"

#include "book/book.h"
#include "book/book_xml.h"
#include "formats/common/xml_parse_utils.h"
#include "library/browser_view_utils.h"
#include "reader/reader_control_scheme.h"
#include "shared/path_constants.h"
#include "shared/orientation_utils.h"
#include "shared/utf8_utils.h"
#include "settings/font_config_utils.h"
#include "settings/prefs_style_value_utils.h"
#include "settings/screen_idle_prefs_utils.h"
#include "sys/stat.h"
#include "sys/time.h"
#include "ui/text_limits.h"
#include <stdio.h>
#include <sys/param.h>
#include <memory>
#include <new>
#include <string>
#include <vector>

#ifndef RECENT_BOOKS_TRACE
#define RECENT_BOOKS_TRACE 0
#endif

#define PARSEBUFSIZE 1024 * 64

namespace {

using settings::ClampLineSpacingSetting;

static void ApplyParagraphPreferences(
    App *app, Text *ts, const settings::ParagraphPreferences &values) {
  app->reader_layout.paragraph_spacing = values.spacing;
  app->reader_layout.paragraph_indent = values.indent;
  app->reader_layout.line_spacing = values.line_spacing;
  if (values.line_spacing_specified)
    ts->linespacing = values.line_spacing;
  app->reader_layout.publisher_text_indent = values.publisher_text_indent;
  app->reader_layout.publisher_block_margins = values.publisher_block_margins;
  app->reader_layout.publisher_horizontal_margins = values.publisher_horizontal_margins;
  app->reader_layout.text_align_mode = values.text_align_mode;
  app->reader_layout.hyphenation = values.hyphenation;
}

}

namespace xml::prefs {

static bool MatchesBookFilename(const char *book_filename,
                                const char *prefs_filename) {
  if (!book_filename || !prefs_filename)
    return false;
  if (strcasecmp(book_filename, prefs_filename) == 0)
    return true;

  const std::string book_norm =
      utf8_utils::NormalizeFsFilenameForIo(book_filename);
  const std::string prefs_norm =
      utf8_utils::NormalizeFsFilenameForIo(prefs_filename);
  if (book_norm.empty() || prefs_norm.empty())
    return false;
  return strcasecmp(book_norm.c_str(), prefs_norm.c_str()) == 0;
}

void start(void *data, const XML_Char *name, const XML_Char **attr) {
  // Central XML dispatcher for preference tags.
  // Each branch maps one persisted element into runtime App/Text state.
  parsedata_t *p = (parsedata_t *)data;
  if (!p->prefs || !p->ts)
    return;
  App *app = p->prefs->GetApp();
  if (!app)
    return;
  Text *ts = p->ts;
  int position = 0; //! Page position in book.
  char filename[MAXPATHLEN];
  char folder[MAXPATHLEN];
  bool current = false;
  int i;

  if (!strcmp(name, "library")) {
    for (i = 0; attr[i]; i += 2)
      if (!strcmp(attr[i], "modtime"))
        p->prefs->modtime = atoi(attr[i + 1]);
  } else if (!strcmp(name, "screen")) {
    int portrait_orientation = app->portrait_orientation;
    bool landscape = app->landscape;
    for (i = 0; attr[i]; i += 2) {
      if (!strcmp(attr[i], "brightness")) {
        // Ignored on 3DS (brightness is system-managed).
      } else if (!strcmp(attr[i], "colorMode")) {
        int mode = atoi(attr[i + 1]);
        app->colorMode = mode;
        ts->SetColorMode(mode);
        UiButtonSkin_SetColorMode(mode);
      } else if (!strcmp(attr[i], "flip")) {
        portrait_orientation = atoi(attr[i + 1])
                                   ? orientation_utils::ORIENT_TURNED_RIGHT
                                   : orientation_utils::ORIENT_TURNED_LEFT;
      } else if (!strcmp(attr[i], "landscape")) {
        landscape = atoi(attr[i + 1]) != 0;
      }
    }
    app->portrait_orientation = (u8)portrait_orientation;
    app->landscape = landscape;
    app->reader_layout.orientation = landscape ? orientation_utils::ORIENT_LANDSCAPE
                                 : app->portrait_orientation;
  } else if (!strcmp(name, "paragraph")) {
    const settings::ParagraphPreferences current = {
        app->reader_layout.paragraph_spacing, app->reader_layout.paragraph_indent, app->reader_layout.line_spacing,
        app->reader_layout.publisher_text_indent, app->reader_layout.publisher_block_margins,
        app->reader_layout.publisher_horizontal_margins, false,
        app->reader_layout.text_align_mode, app->reader_layout.hyphenation};
    const settings::ParagraphPreferences values =
        settings::ParseParagraphPreferences(attr, current);
    ApplyParagraphPreferences(app, ts, values);
  } else if (!strcmp(name, "font")) {
    bool has_fallback_attrs = false;
    for (i = 0; attr[i]; i += 2) {
      if (!strcmp(attr[i], "fallback1") || !strcmp(attr[i], "fallback2") ||
          !strcmp(attr[i], "fallback3") || !strcmp(attr[i], "fallback4")) {
        has_fallback_attrs = true;
        break;
      }
    }
    if (has_fallback_attrs)
      ts->ClearFallbackFonts();

    for (i = 0; attr[i]; i += 2) {
      if (!strcmp(attr[i], "size")) {
        app->reader_layout.font_size = ClampTextPixelSize(atoi(attr[i + 1]));
        ts->SetPixelSize((u8)app->reader_layout.font_size);
      }
      else if (!strcmp(attr[i], "fallback1") && strlen(attr[i + 1]))
        ts->SetFallbackFontFile(0, attr[i + 1]);
      else if (!strcmp(attr[i], "fallback2") && strlen(attr[i + 1]))
        ts->SetFallbackFontFile(1, attr[i + 1]);
      else if (!strcmp(attr[i], "fallback3") && strlen(attr[i + 1]))
        ts->SetFallbackFontFile(2, attr[i + 1]);
      else if (!strcmp(attr[i], "fallback4") && strlen(attr[i + 1]))
        ts->SetFallbackFontFile(3, attr[i + 1]);
      else if (!strcmp(attr[i], "path")) {
        if (strlen(attr[i + 1])) {
          p->prefs->font_dir_pref = std::string(attr[i + 1]);
          app->fontdir = std::string(attr[i + 1]);
          ts->SetFontDir(app->fontdir);
        }
      } else {
        u8 style = 0;
        if (font_config_utils::StyleFromFontPrefAttr(attr[i], &style))
          ts->SetFontFile((char *)attr[i + 1], style);
      }
    }
    if (has_fallback_attrs)
      ts->AutoLoadFallbackFonts();
  } else if (!strcmp(name, "books")) {
    for (i = 0; attr[i]; i += 2) {
      if (!strcmp(attr[i], "reopen"))
        // For prefs where reopen was a string,
        // reopen will get turned off.
        app->reopen = atoi(attr[i + 1]);
      else if (!strcmp(attr[i], "path")) {
        if (strlen(attr[i + 1])) {
          p->prefs->book_dir_pref = std::string(attr[i + 1]);
          app->bookdir = std::string(attr[i + 1]);
        }
      }
    }
  } else if (!strcmp(name, "book")) {
    strcpy(filename, "");
    strcpy(folder, "");
    p->book = NULL;
    current = false;
    position = 0;
    bool mobi_line_wrap_fix = false;
    int style_font_size = -1;
    int style_line_spacing = -1;
    int style_paragraph_spacing = -1;
    int style_publisher_text_indent = -1;
    int style_publisher_block_margins = -1;
    int style_publisher_horizontal_margins = -1;
    int style_text_align = -1;
    std::string hyphenation;
    uint32_t last_opened = 0;
    for (i = 0; attr[i]; i += 2) {
      if (!strcmp(attr[i], "file"))
        snprintf(filename, sizeof(filename), "%s", attr[i + 1]);
      if (!strcmp(attr[i], "folder"))
        snprintf(folder, sizeof(folder), "%s", attr[i + 1]);
      if (!strcmp(attr[i], "page"))
        position = atoi(attr[i + 1]);
      if (!strcmp(attr[i], "mobiLineWrapFix"))
        mobi_line_wrap_fix = atoi(attr[i + 1]) != 0;
      if (!strcmp(attr[i], "fontSize"))
        style_font_size = ClampTextPixelSize(atoi(attr[i + 1]));
      if (!strcmp(attr[i], "lineSpacing"))
        style_line_spacing = ClampLineSpacingSetting(atoi(attr[i + 1]));
      if (!strcmp(attr[i], "paragraphSpacing"))
        style_paragraph_spacing = atoi(attr[i + 1]);
      if (!strcmp(attr[i], "publisherTextIndent"))
        style_publisher_text_indent = atoi(attr[i + 1]) != 0 ? 1 : 0;
      if (!strcmp(attr[i], "publisherBlockMargins"))
        style_publisher_block_margins = atoi(attr[i + 1]) != 0 ? 1 : 0;
      if (!strcmp(attr[i], "textAlign")) {
        const int v = atoi(attr[i + 1]);
        style_text_align = (v >= 0 && v <= 2) ? v : -1;
      }
      if (!strcmp(attr[i], "hyphenation"))
        hyphenation = attr[i + 1];
      if (!strcmp(attr[i], "lastOpened"))
        last_opened = (uint32_t)atol(attr[i + 1]);
      if (!strcmp(attr[i], "current")) {
        // Should warn if multiple books are current...
        // the last current book will win.
        if (atoi(attr[i + 1]))
          current = true;
      }
    }

    style_publisher_horizontal_margins =
        settings::ReadPublisherHorizontalMargins(
            attr, style_publisher_block_margins);

    if (filename[0] && last_opened > 0)
      p->prefs->RememberSavedLastOpened(folder, filename, last_opened);
    if (filename[0]) {
      p->prefs->RememberSavedBookState(
          folder, filename, position, mobi_line_wrap_fix,
          style_font_size, style_line_spacing,
          style_paragraph_spacing, style_publisher_text_indent,
          style_publisher_block_margins,
          style_publisher_horizontal_margins, last_opened, style_text_align,
          hyphenation);
      p->prefs->BeginSavedBookBookmarks(folder, filename);
    }

    // Find the book index for this library entry and set parsing context.
    // Subsequent <bookmark> tags attach to p->book until </book>.
    Book *matched = NULL;
    if (current) {
      p->prefs->SetPendingCurrentBookRestore(
          folder, filename, position, mobi_line_wrap_fix,
          style_font_size, style_line_spacing,
          style_paragraph_spacing, style_publisher_text_indent,
          style_publisher_block_margins,
          style_publisher_horizontal_margins, style_text_align, hyphenation);
    } else {
      std::vector<Book *>::iterator it;
      for (it = app->books.begin(); it < app->books.end(); it++) {
        const char *bookname = (*it)->GetFileName();
        if (MatchesBookFilename(bookname, filename) &&
            (!folder[0] || !strcmp((*it)->GetFolderName(), folder))) {
          matched = *it;
          break;
        }
      }
    }

    if (matched) {
      // bookmark tags will refer to this.
      p->book = matched;
      // Per-book render fixes live alongside progress/bookmarks in prefs.
      matched->SetMobiLineWrapFix(mobi_line_wrap_fix);
      matched->SetStyleFontSizeOverride(style_font_size);
      matched->SetStyleLineSpacingOverride(style_line_spacing);
      matched->SetStyleParagraphSpacingOverride(style_paragraph_spacing);
      matched->SetStylePublisherTextIndentOverride(style_publisher_text_indent);
      matched->SetStylePublisherBlockMarginsOverride(style_publisher_block_margins);
      matched->SetStylePublisherHorizontalMarginsOverride(
          style_publisher_horizontal_margins);
      matched->SetStyleTextAlignOverride(style_text_align);
      matched->SetHyphenationOverride(hyphenation);
      if (last_opened > 0)
        matched->SetLastOpenedTime(last_opened);
#if RECENT_BOOKS_TRACE
      DBG_LOGF(app, "recently-opened: read lastOpened=%lu matched=%s file=\"%s\"",
               (unsigned long)last_opened,
               matched ? "yes" : "no",
               filename);
#endif

      if (current) {
        // Set this book as current.
        app->SetCurrentBook(matched);
        app->SetSelectedBook(matched);
      }
      if (position)
        // Set current page in this book.
        matched->SetPosition(position - 1);
    }
  } else if (!strcmp(name, "bookmark")) {
    for (i = 0; attr[i]; i += 2) {
      if (!strcmp(attr[i], "page"))
        position = atoi(attr[i + 1]);
    }

    if (p->book) {
      p->book->GetBookmarks().push_back(position - 1);
    } else if (p->prefs) {
      p->prefs->AddPendingCurrentBookBookmark(position - 1);
    }
    if (p->prefs && position > 0)
      p->prefs->RememberSavedBookBookmark(position - 1);
  } else if (!strcmp(name, "margin")) {
    for (i = 0; attr[i]; i += 2) {
      if (!strcmp(attr[i], "left"))
        ts->margin.left = atoi(attr[i + 1]);
      if (!strcmp(attr[i], "right"))
        ts->margin.right = atoi(attr[i + 1]);
      if (!strcmp(attr[i], "top"))
        ts->margin.top = atoi(attr[i + 1]);
      if (!strcmp(attr[i], "bottom")) {
        int parsedBottom = atoi(attr[i + 1]);
        // 3DS screens are 400/320px tall; legacy DS values like 65 leave too
        // much blank area, especially on the 320px screen.
        ts->margin.bottom = MIN(MAX(parsedBottom, 16), 36);
      }
    }
  } else if (!strcmp(name, "option")) {
    for (i = 0; attr[i]; i += 2) {
      if (!strcmp(attr[i], "swapshoulder"))
        p->prefs->swapshoulder = atoi(attr[i + 1]);
      if (!strcmp(attr[i], "time24h"))
        p->prefs->time24h = atoi(attr[i + 1]);
      if (!strcmp(attr[i], "showTimeRemaining"))
        p->prefs->show_time_remaining = atoi(attr[i + 1]) != 0;
      if (!strcmp(attr[i], "browserView")) {
        p->prefs->browser_view_mode =
            browser_view_utils::ParsePrefValue(attr[i + 1]);
      }
      if (!strcmp(attr[i], "fixedLayoutWideTopScreen"))
        p->prefs->fixed_layout_wide_top_screen = atoi(attr[i + 1]) != 0;
      if (!strcmp(attr[i], "fixedLayoutRtl")) {
        p->prefs->fixed_layout_rtl = atoi(attr[i + 1]) != 0;
      }
      if (!strcmp(attr[i], "circlePadPageTurn")) {
        p->prefs->circle_pad_page_turn = atoi(attr[i + 1]) != 0;
      }
      if (!strcmp(attr[i], "disableEbookImages"))
        p->prefs->disable_ebook_images = atoi(attr[i + 1]) != 0;
      if (!strcmp(attr[i], "controlsPortrait"))
        p->prefs->control_scheme_portrait =
            (uint8_t)ClampControlScheme(atoi(attr[i + 1]));
      if (!strcmp(attr[i], "dimScreensMin"))
        p->prefs->dim_screens_min = settings::NearestDimScreensMin(atoi(attr[i + 1]));
      if (!strcmp(attr[i], "screensOffMin"))
        p->prefs->screens_off_min = settings::NearestScreensOffMin(atoi(attr[i + 1]));
      if (!strcmp(attr[i], "lastSeenVersion"))
        p->prefs->last_seen_version = attr[i + 1];
      if (!strcmp(attr[i], "controlsLandscape"))
        p->prefs->control_scheme_landscape =
            (uint8_t)ClampControlScheme(atoi(attr[i + 1]));
      if (!strcmp(attr[i], "librarySortMode")) {
        int m = atoi(attr[i + 1]);
        if (m >= 0 && m < LIBRARY_SORT_COUNT)
          p->prefs->library_sort_mode = static_cast<LibrarySortMode>(m);
      }
    }
  }
}

void end(void *data, const char *name) {
  //! Exit element callback for the prefs file.
  parsedata_t *p = (parsedata_t *)data;
  if (!strcmp(name, "book")) {
    if (p->prefs)
      p->prefs->EndSavedBookBookmarks();
    p->book = NULL;
    if (p->prefs)
      p->prefs->EndPendingCurrentBookRestoreEntry();
  }
}

} // namespace xml::prefs

namespace {

static std::string XmlEscapeAttr(const char *value) {
  if (!value)
    return std::string();
  std::string out;
  const size_t len = strlen(value);
  out.reserve(len + (len / 4));
  for (size_t i = 0; i < len; i++) {
    const unsigned char c = (unsigned char)value[i];
    if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') {
      // XML 1.0 forbids most C0 control chars in attributes.
      out.push_back(' ');
      continue;
    }
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    case '\'':
      out += "&apos;";
      break;
    default:
      out.push_back(c);
      break;
    }
  }
  return out;
}

} // namespace

// Renames an unparseable prefs copy to its .corrupt name, replacing an older
// one (rename does not overwrite on the SD card).
static bool MoveAside(const std::string &path, const std::string &aside) {
  if (remove(aside.c_str()) != 0 && errno != ENOENT)
    return false;
  return rename(path.c_str(), aside.c_str()) == 0 || errno == ENOENT;
}

Prefs::Prefs(App *_app) {
  app = _app ? _app : App::GetInstance();
  Init();
}
Prefs::~Prefs() {}

//! \return 0: success, 255: file open failure, 254: no bytes read, 253: parse
//! failure.
//! Returns XML_ERROR_NO_MEMORY if the parser state cannot be allocated.
int Prefs::Read() {
  int err = 0;
  ClearPendingCurrentBookRestore();
  last_opened_by_book_key.clear();
  saved_state_by_book_key.clear();

  const std::string main_path = paths::GetPrefsFile();
  const std::string backup_path = paths::GetPrefsBackupFile();
  enum { kValid, kMissing, kUnreadable };
  // Validate a whole file before any attribute reaches the application.
  // A truncated main file must not leave partial state behind.
  int probe_error = 0;
  auto Probe = [&](const std::string &path) -> int {
    FILE *probe = fopen(path.c_str(), "rb");
    if (!probe) {
      probe_error = 255;
      return errno == ENOENT ? kMissing : kUnreadable;
    }
    xml_parse_utils::XmlParserOptions check;
    check.unknown_encoding = xml::book::unknown;
    xml_parse_utils::XmlParseResult checked =
        xml_parse_utils::ParseXmlFileStream(probe, check, PARSEBUFSIZE);
    const bool read_failed = ferror(probe) != 0;
    fclose(probe);
    if (!checked.ok || read_failed) {
      probe_error = checked.ok ? 255 : (int)checked.error_code;
      return kUnreadable;
    }
    return kValid;
  };

  std::unique_ptr<parsedata_t> pdata_owner(new (std::nothrow) parsedata_t);
  if (!pdata_owner)
    return XML_ERROR_NO_MEMORY;

  const int main_state = Probe(main_path);
  const int main_error = probe_error;
  const char *source_path = main_path.c_str();
  main_corrupt_ = false;
  main_quarantine_ = false;
  backup_quarantine_ = false;
  font_dir_pref.clear();
  book_dir_pref.clear();
  if (main_state != kValid) {
    const int backup_state = Probe(backup_path);
    if (backup_state == kValid) {
      source_path = backup_path.c_str();
      // A readable but invalid main file is replaced on the next write
      // without rotating the good backup out of the way.
      main_corrupt_ = main_state == kUnreadable;
    } else {
      // Nothing usable: start from defaults, but keep the damaged copies
      // under their .corrupt names rather than overwrite them.
      main_quarantine_ = main_state == kUnreadable;
      backup_quarantine_ = backup_state == kUnreadable;
      return main_state == kMissing ? probe_error : main_error;
    }
  }
  FILE *fp = fopen(source_path, "rb");
  if (!fp)
    return 255;

  parsedata_t &pdata = *pdata_owner;
  parse_init(&pdata);
  pdata.prefs = this;
  pdata.reporter = app;
  pdata.ts = app->ts.get();

  xml_parse_utils::XmlParserOptions options;
  options.start_element = xml::prefs::start;
  options.end_element = xml::prefs::end;
  options.unknown_encoding = xml::book::unknown;
  options.user_data = &pdata;
  xml_parse_utils::XmlParseResult result =
      xml_parse_utils::ParseXmlFileStream(fp, options, PARSEBUFSIZE);
  fclose(fp);
  if (!result.ok)
    err = (int)result.error_code;
  return err;
}

void Prefs::Apply() {
  //! After Read().
  if (swapshoulder) {
    std::swap(app->key.l, app->key.r);
    std::swap(app->key.zl, app->key.zr);
  }
}

void Prefs::ClearPendingCurrentBookRestore() {
  pending_current_book_restore = false;
  collecting_pending_current_book = false;
  pending_current_folder.clear();
  pending_current_filename.clear();
  pending_current_position = 0;
  pending_current_mobi_line_wrap_fix = false;
  pending_current_style_font_size = -1;
  pending_current_style_line_spacing = -1;
  pending_current_style_paragraph_spacing = -1;
  pending_current_style_publisher_text_indent = -1;
  pending_current_style_publisher_block_margins = -1;
  pending_current_style_publisher_horizontal_margins = -1;
  pending_current_style_text_align = -1;
  pending_current_hyphenation.clear();
  pending_current_bookmarks.clear();
}

void Prefs::SetPendingCurrentBookRestore(
    const char *folder, const char *filename, int position,
    bool mobi_line_wrap_fix, int style_font_size, int style_line_spacing,
    int style_paragraph_spacing,
    int style_publisher_text_indent, int style_publisher_block_margins,
    int style_publisher_horizontal_margins, int style_text_align,
    const std::string &hyphenation) {
  pending_current_book_restore = filename && filename[0];
  collecting_pending_current_book = pending_current_book_restore;
  pending_current_folder = folder ? folder : "";
  pending_current_filename = filename ? filename : "";
  pending_current_position = position;
  pending_current_mobi_line_wrap_fix = mobi_line_wrap_fix;
  pending_current_style_font_size = style_font_size;
  pending_current_style_line_spacing = style_line_spacing;
  pending_current_style_paragraph_spacing = style_paragraph_spacing;
  pending_current_style_publisher_text_indent = style_publisher_text_indent;
  pending_current_style_publisher_block_margins =
      style_publisher_block_margins;
  pending_current_style_publisher_horizontal_margins =
      style_publisher_horizontal_margins;
  pending_current_style_text_align = style_text_align;
  pending_current_hyphenation = hyphenation;
  pending_current_bookmarks.clear();
}

void Prefs::AddPendingCurrentBookBookmark(uint16_t page) {
  if (collecting_pending_current_book)
    pending_current_bookmarks.push_back(page);
}

void Prefs::EndPendingCurrentBookRestoreEntry() {
  collecting_pending_current_book = false;
}

bool Prefs::ApplyPendingCurrentBookRestore() {
  if (!pending_current_book_restore || !app)
    return false;

  Book *matched = app->RestoreSavedBookSelection(
      pending_current_folder.c_str(), pending_current_filename.c_str());
  if (!matched) {
    ClearPendingCurrentBookRestore();
    return false;
  }

  matched->SetMobiLineWrapFix(pending_current_mobi_line_wrap_fix);
  matched->SetStyleFontSizeOverride(pending_current_style_font_size);
  matched->SetStyleLineSpacingOverride(pending_current_style_line_spacing);
  matched->SetStyleParagraphSpacingOverride(
      pending_current_style_paragraph_spacing);
  matched->SetStylePublisherTextIndentOverride(
      pending_current_style_publisher_text_indent);
  matched->SetStylePublisherBlockMarginsOverride(
      pending_current_style_publisher_block_margins);
  matched->SetStylePublisherHorizontalMarginsOverride(
      pending_current_style_publisher_horizontal_margins);
  matched->SetStyleTextAlignOverride(pending_current_style_text_align);
  matched->SetHyphenationOverride(pending_current_hyphenation);
  if (pending_current_position)
    matched->SetPosition(pending_current_position - 1);
  // Discovery may already have applied the saved-state map to this Book.
  // Restoration replaces its saved bookmarks instead of appending them twice.
  matched->GetBookmarks().clear();
  for (size_t i = 0; i < pending_current_bookmarks.size(); i++)
    matched->GetBookmarks().push_back(pending_current_bookmarks[i]);

  app->SetCurrentBook(matched);
  app->SetSelectedBook(matched);
  ClearPendingCurrentBookRestore();
  return true;
}

void Prefs::RememberSavedBookState(
    const char *folder, const char *filename, int position,
    bool mobi_line_wrap_fix, int style_font_size, int style_line_spacing,
    int style_paragraph_spacing, int style_publisher_text_indent,
    int style_publisher_block_margins,
    int style_publisher_horizontal_margins, uint32_t last_opened,
    int style_text_align, const std::string &hyphenation) {
  if (!filename || !filename[0])
    return;
  SavedBookState state;
  state.position = position;
  state.mobi_line_wrap_fix = mobi_line_wrap_fix;
  state.style_font_size = style_font_size;
  state.style_line_spacing = style_line_spacing;
  state.style_paragraph_spacing = style_paragraph_spacing;
  state.style_publisher_text_indent = style_publisher_text_indent;
  state.style_publisher_block_margins = style_publisher_block_margins;
  state.style_publisher_horizontal_margins =
      style_publisher_horizontal_margins;
  state.style_text_align = style_text_align;
  state.hyphenation = hyphenation;
  state.last_opened = last_opened;
  ::RememberSavedBookState(&saved_state_by_book_key, folder, filename, state);
}

void Prefs::BeginSavedBookBookmarks(const char *folder, const char *filename) {
  saved_bookmarks_key = MakeSavedBookKey(folder, filename);
}

void Prefs::RememberSavedBookBookmark(uint16_t page) {
  SavedBookStateMap::iterator it =
      saved_state_by_book_key.find(saved_bookmarks_key);
  if (!saved_bookmarks_key.empty() && it != saved_state_by_book_key.end())
    it->second.bookmarks.push_back(page);
}

void Prefs::EndSavedBookBookmarks() { saved_bookmarks_key.clear(); }

void Prefs::RememberSavedLastOpened(const char *folder, const char *filename,
                                    uint32_t last_opened) {
  if (!filename || !filename[0] || last_opened == 0)
    return;
  last_opened_by_book_key[MakeSavedBookKey(folder, filename)] = last_opened;
}

void Prefs::ApplySavedBookState(Book *book) const {
  if (!book)
    return;
  const std::string book_key = MakeSavedBookKey(book->GetFolderName(), book->GetFileName());
  const auto state_it =
      saved_state_by_book_key.find(book_key);
  if (state_it != saved_state_by_book_key.end()) {
    const SavedBookState &state = state_it->second;
    book->SetMobiLineWrapFix(state.mobi_line_wrap_fix);
    book->SetStyleFontSizeOverride(state.style_font_size);
    book->SetStyleLineSpacingOverride(state.style_line_spacing);
    book->SetStyleParagraphSpacingOverride(state.style_paragraph_spacing);
    book->SetStylePublisherTextIndentOverride(state.style_publisher_text_indent);
    book->SetStylePublisherBlockMarginsOverride(
        state.style_publisher_block_margins);
    book->SetStylePublisherHorizontalMarginsOverride(
        state.style_publisher_horizontal_margins);
    book->SetStyleTextAlignOverride(state.style_text_align);
    book->SetHyphenationOverride(state.hyphenation);
    if (state.position > 0)
      book->SetPosition(state.position - 1);
    if (state.last_opened > 0)
      book->SetLastOpenedTime(state.last_opened);
    for (size_t i = 0; i < state.bookmarks.size(); i++)
      book->GetBookmarks().push_back(state.bookmarks[i]);
  }

  const auto it =
      last_opened_by_book_key.find(book_key);
  if (it != last_opened_by_book_key.end())
    book->SetLastOpenedTime(it->second);
}

//! Coalesce rapid settings changes; normal exit still writes immediately.
void Prefs::RequestWrite() {
  write_pending = true;
  write_due_ms = osGetTime() + 2000;
}

bool Prefs::FlushPendingWrite(bool force) {
  if (!write_pending || (!force && osGetTime() < write_due_ms))
    return false;
  Write();
  return true;
}

//! Write settings to a temporary file, then replace the current preferences.
//! \return 0 on success, 255 on failure.
static void Appendf(std::string *out, const char *fmt, ...) {
  char stack[512];
  va_list ap;
  va_start(ap, fmt);
  va_list copy;
  va_copy(copy, ap);
  const int n = vsnprintf(stack, sizeof(stack), fmt, ap);
  va_end(ap);
  if (n >= 0 && (size_t)n < sizeof(stack)) {
    out->append(stack, (size_t)n);
  } else if (n >= 0) {
    std::string big((size_t)n + 1, '\0');
    vsnprintf(&big[0], big.size(), fmt, copy);
    out->append(big.data(), (size_t)n);
  }
  va_end(copy);
}

int Prefs::Write() {
  const uint64_t write_start = osGetTime();
  // Failed writes remain pending, but retries must not stall every frame.
  write_pending = true;
  write_due_ms = write_start + 5000;
  Text *ts = app ? app->ts.get() : nullptr;

  std::string out;
  out.reserve(last_committed.size() + 256);
#ifdef DSLIBRIS_DEBUG
  uint64_t log_ms = 0, prepare_ms = 0;
  uint64_t prepare_begin = 0;
  const uint64_t write_open_done = osGetTime();
#endif
  Appendf(&out, "<dslibris format=\"2\">\n");
  Appendf(&out,
      "<option swapshoulder=\"%d\" time24h=\"%d\" showTimeRemaining=\"%d\" browserView=\"%s\" fixedLayoutRtl=\"%d\" fixedLayoutWideTopScreen=\"%d\" circlePadPageTurn=\"%d\" librarySortMode=\"%d\" disableEbookImages=\"%d\" controlsPortrait=\"%d\" controlsLandscape=\"%d\" dimScreensMin=\"%d\" screensOffMin=\"%d\" lastSeenVersion=\"%s\" />\n",
          swapshoulder, time24h,
      show_time_remaining ? 1 : 0,
          browser_view_utils::ToPrefValue(browser_view_mode),
          fixed_layout_rtl ? 1 : 0,
          fixed_layout_wide_top_screen ? 1 : 0,
          circle_pad_page_turn ? 1 : 0,
          static_cast<int>(library_sort_mode),
          disable_ebook_images ? 1 : 0,
          (int)control_scheme_portrait,
          (int)control_scheme_landscape,
          (int)dim_screens_min,
          (int)screens_off_min,
          XmlEscapeAttr(last_seen_version.c_str()).c_str());
  Appendf(&out,
          "\t<screen colorMode=\"%d\" flip=\"%d\" landscape=\"%d\" />\n",
          ts ? ts->GetColorMode() : 0,
          app && orientation_utils::IsTurnedRight(app->portrait_orientation)
              ? 1
              : 0,
          app && app->landscape ? 1 : 0);
  Appendf(&out,
          "\t<margin top=\"%d\" left=\"%d\" bottom=\"%d\" right=\"%d\" />\n",
          ts ? ts->margin.top : 0, ts ? ts->margin.left : 0,
          ts ? ts->margin.bottom : 0, ts ? ts->margin.right : 0);

#ifdef DSLIBRIS_DEBUG
  prepare_begin = osGetTime();
#endif
  const std::string font_regular =
      XmlEscapeAttr(ts ? ts->GetFontFile(TEXT_STYLE_REGULAR).c_str() : "");
  const std::string font_bold =
      XmlEscapeAttr(ts ? ts->GetFontFile(TEXT_STYLE_BOLD).c_str() : "");
  const std::string font_italic =
      XmlEscapeAttr(ts ? ts->GetFontFile(TEXT_STYLE_ITALIC).c_str() : "");
  const std::string font_bolditalic =
      XmlEscapeAttr(ts ? ts->GetFontFile(TEXT_STYLE_BOLDITALIC).c_str() : "");
  const std::string font_browser =
      XmlEscapeAttr(ts ? ts->GetFontFile(TEXT_STYLE_BROWSER).c_str() : "");
  const std::string font_mono =
      XmlEscapeAttr(ts ? ts->GetFontFile(TEXT_STYLE_MONO).c_str() : "");
  const std::string font_mono_bold =
      XmlEscapeAttr(ts ? ts->GetFontFile(TEXT_STYLE_MONO_BOLD).c_str() : "");
  const std::string font_mono_italic =
      XmlEscapeAttr(ts ? ts->GetFontFile(TEXT_STYLE_MONO_ITALIC).c_str() : "");
  const std::string font_mono_bolditalic =
      XmlEscapeAttr(ts ? ts->GetFontFile(TEXT_STYLE_MONO_BOLDITALIC).c_str() : "");
  const std::string fallback1 =
      XmlEscapeAttr(ts ? ts->GetFallbackFontFile(0).c_str() : "");
  const std::string fallback2 =
      XmlEscapeAttr(ts ? ts->GetFallbackFontFile(1).c_str() : "");
  const std::string fallback3 =
      XmlEscapeAttr(ts ? ts->GetFallbackFontFile(2).c_str() : "");
  const std::string fallback4 =
      XmlEscapeAttr(ts ? ts->GetFallbackFontFile(3).c_str() : "");

#ifdef DSLIBRIS_DEBUG
  prepare_ms += osGetTime() - prepare_begin;
#endif

  // Only folders the user configured are persisted, never auto-chosen ones.
  const std::string font_path_attr =
      font_dir_pref.empty()
          ? std::string()
          : " path=\"" + XmlEscapeAttr(font_dir_pref.c_str()) + "\"";
  const std::string book_path_attr =
      book_dir_pref.empty()
          ? std::string()
          : " path=\"" + XmlEscapeAttr(book_dir_pref.c_str()) + "\"";
  Appendf(&out,
          "\t<font size=\"%d\" %s=\"%s\" %s=\"%s\" %s=\"%s\" "
          "%s=\"%s\" %s=\"%s\" %s=\"%s\" %s=\"%s\" %s=\"%s\" "
          "%s=\"%s\" fallback1=\"%s\" "
          "fallback2=\"%s\" fallback3=\"%s\" fallback4=\"%s\"%s />\n",
          app ? app->reader_layout.font_size : (ts ? ts->GetPixelSize() : 12),
          font_config_utils::FontPrefAttrForStyle(TEXT_STYLE_REGULAR),
          font_regular.c_str(),
          font_config_utils::FontPrefAttrForStyle(TEXT_STYLE_BOLD),
          font_bold.c_str(),
          font_config_utils::FontPrefAttrForStyle(TEXT_STYLE_ITALIC),
          font_italic.c_str(),
          font_config_utils::FontPrefAttrForStyle(TEXT_STYLE_BOLDITALIC),
          font_bolditalic.c_str(),
          font_config_utils::FontPrefAttrForStyle(TEXT_STYLE_BROWSER),
          font_browser.c_str(),
          font_config_utils::FontPrefAttrForStyle(TEXT_STYLE_MONO),
          font_mono.c_str(),
          font_config_utils::FontPrefAttrForStyle(TEXT_STYLE_MONO_BOLD),
          font_mono_bold.c_str(),
          font_config_utils::FontPrefAttrForStyle(TEXT_STYLE_MONO_ITALIC),
          font_mono_italic.c_str(),
          font_config_utils::FontPrefAttrForStyle(TEXT_STYLE_MONO_BOLDITALIC),
          font_mono_bolditalic.c_str(), fallback1.c_str(), fallback2.c_str(),
          fallback3.c_str(), fallback4.c_str(), font_path_attr.c_str());
  Appendf(&out,
          "\t<paragraph indent=\"%d\" spacing=\"%d\" lineSpacing=\"%d\" publisherTextIndent=\"%d\" publisherBlockMargins=\"%d\" publisherHorizontalMargins=\"%d\" textAlign=\"%d\" hyphenation=\"%d\" />\n",
          app->reader_layout.paragraph_indent, app->reader_layout.paragraph_spacing, app->reader_layout.line_spacing,
          app->reader_layout.publisher_text_indent ? 1 : 0,
          app->reader_layout.publisher_block_margins ? 1 : 0,
          app->reader_layout.publisher_horizontal_margins ? 1 : 0,
          app->reader_layout.text_align_mode,
          app->reader_layout.hyphenation ? 1 : 0);
  Appendf(&out, "\t<books reopen=\"%d\"%s>\n", app->reopen,
          book_path_attr.c_str());

  // Merge the visible folder into the complete state loaded from disk. Browser
  // navigation replaces app->books, so serializing that vector directly would
  // erase progress for every folder that is not currently visible.
#ifdef DSLIBRIS_DEBUG
  prepare_begin = osGetTime();
#endif
  std::string current_book_key;
  for (int i = 0; i < app->BookCount(); i++) {
    Book *book = app->books[i];
    if (!book || book->IsBrowserFolder())
      continue;
    SavedBookState state;
    state.position = book->GetPosition() + 1;
    state.mobi_line_wrap_fix = book->GetMobiLineWrapFix();
    state.style_font_size = book->GetStyleFontSizeOverride();
    state.style_line_spacing = book->GetStyleLineSpacingOverride();
    state.style_paragraph_spacing = book->GetStyleParagraphSpacingOverride();
    state.style_publisher_text_indent =
        book->GetStylePublisherTextIndentOverride();
    state.style_publisher_block_margins =
        book->GetStylePublisherBlockMarginsOverride();
    state.style_publisher_horizontal_margins =
        book->GetStylePublisherHorizontalMarginsOverride();
    state.style_text_align = book->GetStyleTextAlignOverride();
    state.hyphenation = book->GetHyphenationOverride();
    state.last_opened = book->GetLastOpenedTime();
    const std::list<u16> &bookmarks = book->GetBookmarks();
    for (std::list<u16>::const_iterator j = bookmarks.begin();
         j != bookmarks.end(); ++j)
      state.bookmarks.push_back(*j);
    ::RememberSavedBookState(&saved_state_by_book_key, book->GetFolderName(),
                             book->GetFileName(), state);
    if (app->GetCurrentBook() == book)
      current_book_key =
          MakeSavedBookKey(book->GetFolderName(), book->GetFileName());
  }

#ifdef DSLIBRIS_DEBUG
  prepare_ms += osGetTime() - prepare_begin;
#endif

  for (SavedBookStateMap::const_iterator it = saved_state_by_book_key.begin();
       it != saved_state_by_book_key.end(); ++it) {
#ifdef DSLIBRIS_DEBUG
    prepare_begin = osGetTime();
#endif
    std::string folder;
    std::string filename;
    if (!SplitSavedBookKey(it->first, &folder, &filename))
      continue;
    const SavedBookState &state = it->second;
    const std::string escaped_filename = XmlEscapeAttr(filename.c_str());
    const std::string escaped_folder = XmlEscapeAttr(folder.c_str());
#ifdef DSLIBRIS_DEBUG
    prepare_ms += osGetTime() - prepare_begin;
#endif
    Appendf(&out, "\t\t<book file=\"%s\" folder=\"%s\" page=\"%d\"",
            escaped_filename.c_str(), escaped_folder.c_str(),
            state.position);
    // Only persist the override when enabled so old prefs stay readable.
    if (state.mobi_line_wrap_fix)
      Appendf(&out, " mobiLineWrapFix=\"1\"");
    if (state.style_font_size >= 0)
      Appendf(&out, " fontSize=\"%d\"", state.style_font_size);
    if (state.style_line_spacing >= 0)
      Appendf(&out, " lineSpacing=\"%d\"", state.style_line_spacing);
    if (state.style_paragraph_spacing >= 0)
      Appendf(&out, " paragraphSpacing=\"%d\"", state.style_paragraph_spacing);
    if (state.style_publisher_text_indent >= 0)
      Appendf(&out, " publisherTextIndent=\"%d\"",
              state.style_publisher_text_indent);
    if (state.style_publisher_block_margins >= 0)
      Appendf(&out, " publisherBlockMargins=\"%d\"",
              state.style_publisher_block_margins);
    // Persist inherit (-1) too: absence means an old combined-margin setting.
    Appendf(&out, " publisherHorizontalMargins=\"%d\"",
            state.style_publisher_horizontal_margins);
    if (state.style_text_align >= 0)
      Appendf(&out, " textAlign=\"%d\"", state.style_text_align);
    if (!state.hyphenation.empty())
      Appendf(&out, " hyphenation=\"%s\"",
              XmlEscapeAttr(state.hyphenation.c_str()).c_str());
    if (state.last_opened > 0) {
      Appendf(&out, " lastOpened=\"%lu\"", (unsigned long)state.last_opened);
#if RECENT_BOOKS_TRACE
#ifdef DSLIBRIS_DEBUG
      const uint64_t log_begin = osGetTime();
#endif
      DBG_LOGF(app, "recently-opened: write lastOpened=%lu for \"%s\"",
               (unsigned long)state.last_opened, filename.c_str());
#ifdef DSLIBRIS_DEBUG
      log_ms += osGetTime() - log_begin;
#endif
#endif
    }
    if (it->first == current_book_key)
      Appendf(&out, " current=\"1\"");
#ifdef DSLIBRIS_DEBUG
    if (it->first == current_book_key) {
      const uint64_t log_begin = osGetTime();
      DBG_LOGF(app,
               "PROGRESS write current book=%s page=%d",
               filename.c_str(), state.position);
      log_ms += osGetTime() - log_begin;
    }
#endif
    Appendf(&out, ">\n");
    for (size_t j = 0; j < state.bookmarks.size(); ++j) {
      Appendf(&out, "\t\t\t<bookmark page=\"%d\" word=\"%d\" />\n",
              state.bookmarks[j] + 1, 0);
    }

    Appendf(&out, "\t\t</book>\n");
  }

  Appendf(&out, "\t</books>\n");

  Appendf(&out, "</dslibris>\n");
  Appendf(&out, "\n");
#ifdef DSLIBRIS_DEBUG
  const long serialized_bytes = (long)out.size();
  const uint64_t write_body_done = osGetTime();
#endif
  bool ok = true;
  bool skipped = false;
  if (have_last_committed && out == last_committed) {
    skipped = true;
  } else {
    const uint64_t commit_begin = osGetTime();
    // Damaged copies are moved aside before anything replaces them.
    if (main_quarantine_ &&
        MoveAside(paths::GetPrefsFile(), paths::GetPrefsCorruptFile()))
      main_quarantine_ = false;
    if (backup_quarantine_ &&
        MoveAside(paths::GetPrefsBackupFile(),
                  paths::GetPrefsBackupCorruptFile()))
      backup_quarantine_ = false;
    if (main_quarantine_ || backup_quarantine_) {
      ok = false;
    } else if (main_corrupt_ && remove(paths::GetPrefsFile().c_str()) != 0 &&
               errno != ENOENT) {
      // Dropping the invalid main file makes CommitBytes keep the good backup.
      ok = false;
    } else {
      ok = prefs_file_utils::CommitBytes(
          out.data(), out.size(), paths::GetPrefsFile(),
          paths::GetPrefsTempFile(), paths::GetPrefsSpareFile(),
          paths::GetPrefsBackupFile());
    }
    sd_space_monitor::NoteWrite(osGetTime() - commit_begin);
    if (ok) {
      main_corrupt_ = false;
      last_committed.swap(out);
      have_last_committed = true;
    }
  }
  (void)skipped;
  write_pending = !ok;
  if (!ok)
    write_due_ms = osGetTime() + 5000;
#ifdef DSLIBRIS_DEBUG
  const uint64_t write_done = osGetTime();
  if (skipped)
    DBG_LOGF(app, "PREFS write skipped unchanged bytes=%u",
             (unsigned)last_committed.size());
  DBG_LOGF(app, "TIMING: prefs_write ms=%llu ok=%u books=%u open_ms=%llu body_ms=%llu commit_ms=%llu",
           (unsigned long long)(write_done - write_start), ok ? 1u : 0u,
           (unsigned)saved_state_by_book_key.size(),
           (unsigned long long)(write_open_done - write_start),
           (unsigned long long)(write_body_done - write_open_done),
           (unsigned long long)(write_done - write_body_done));
#endif
#ifdef DSLIBRIS_DEBUG
  DBG_LOGF(app,
           "PREFS IO bytes=%ld prepare_ms=%llu format_stdio_ms=%llu log_ms=%llu "
           "commit_ms=%llu buffer=16384",
           serialized_bytes, (unsigned long long)prepare_ms,
           (unsigned long long)(write_body_done - write_open_done - log_ms - prepare_ms),
           (unsigned long long)log_ms,
           (unsigned long long)(write_done - write_body_done));
#endif
  return ok ? 0 : 255;
}

// The one list of default values: a new setting goes here.
void Prefs::ResetSettings() {
  swapshoulder = false;
  time24h = true;
  show_time_remaining = false;
  browser_view_mode = BROWSER_VIEW_GALLERY;
  fixed_layout_rtl = false;
  fixed_layout_wide_top_screen = false;
  circle_pad_page_turn = true;
  disable_ebook_images = false;
  control_scheme_portrait = CONTROL_SCHEME_DEFAULT;
  control_scheme_landscape = CONTROL_SCHEME_DEFAULT;
  dim_screens_min = 3;
  screens_off_min = 10;
  library_sort_mode = LIBRARY_SORT_TITLE;
}

void Prefs::Init() {
  ResetSettings();
  font_dir_pref.clear();
  book_dir_pref.clear();
  main_corrupt_ = false;
  main_quarantine_ = false;
  backup_quarantine_ = false;
  write_pending = false;
  have_last_committed = false;
  last_committed.clear();
  write_due_ms = 0;
  modtime = 0; // fill this in with gettimeofday()
  last_seen_version.clear();
  last_opened_by_book_key.clear();
  saved_state_by_book_key.clear();
  ClearPendingCurrentBookRestore();
}
