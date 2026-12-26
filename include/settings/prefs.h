/*
    3dslibris - prefs.h
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Summary:
    - Preferences persistence API (read/apply/write).
    - Stores input/display options and per-book state in XML prefs file.
*/

#pragma once

#include "library/browser_view_mode.h"
#include "library/library_sort_mode.h"
#include "settings/prefs_book_state.h"

#include <stdint.h>
#include <string>
#include <vector>

class App;
class Book;

class Prefs {
public:
  Prefs(App *app);
  ~Prefs();
  void Apply();
  int Read();
  int Write();
  void RequestWrite();
  bool FlushPendingWrite(bool force = false);
  // Every user setting back to its default; book state and folders are kept.
  void ResetSettings();
  void ClearPendingCurrentBookRestore();
  void SetPendingCurrentBookRestore(const char *folder, const char *filename,
                                    int position,
                                    bool mobi_line_wrap_fix,
                                    int style_font_size,
                                    int style_line_spacing,
                                    int style_paragraph_spacing,
                                    int style_publisher_text_indent,
                                    int style_publisher_block_margins,
                                    int style_publisher_horizontal_margins,
                                    int style_text_align = -1,
                                    const std::string &hyphenation = "");
  void AddPendingCurrentBookBookmark(uint16_t page);
  void EndPendingCurrentBookRestoreEntry();
  bool ApplyPendingCurrentBookRestore();
  void RememberSavedLastOpened(const char *folder, const char *filename,
                               uint32_t last_opened);
  void RememberSavedBookState(const char *folder, const char *filename,
                              int position, bool mobi_line_wrap_fix,
                              int style_font_size, int style_line_spacing,
                              int style_paragraph_spacing,
                              int style_publisher_text_indent,
                              int style_publisher_block_margins,
                              int style_publisher_horizontal_margins,
                              uint32_t last_opened,
                              int style_text_align = -1,
                              const std::string &hyphenation = "");
  void BeginSavedBookBookmarks(const char *folder, const char *filename);
  void RememberSavedBookBookmark(uint16_t page);
  void EndSavedBookBookmarks();
  void ApplySavedBookState(Book *book) const;
  App *GetApp() const { return app; }
  long modtime;
  bool swapshoulder;
  bool time24h;
  bool show_time_remaining;
  BrowserViewMode browser_view_mode;
  bool fixed_layout_rtl;
  bool fixed_layout_wide_top_screen;
  bool circle_pad_page_turn;
  bool disable_ebook_images;
  // ControlScheme ids (reader/reader_control_scheme.h), per orientation group
  uint8_t control_scheme_portrait;
  uint8_t control_scheme_landscape;
  // Idle minutes before dimming / turning screens off; 0 = Off.
  uint8_t dim_screens_min;
  uint8_t screens_off_min;
  std::string last_seen_version; // release notes shown once per version
  LibrarySortMode library_sort_mode;
  // Folders the user configured in the prefs file; empty means automatic.
  std::string font_dir_pref;
  std::string book_dir_pref;

private:
  App *app;
  bool write_pending;
  // Main file was invalid and the backup was loaded instead.
  bool main_corrupt_;
  // Neither copy was readable: the next write first moves the damaged
  // copies to their .corrupt names instead of overwriting them.
  bool main_quarantine_;
  bool backup_quarantine_;
  // Bytes of the last successfully committed prefs file (identical writes skip).
  std::string last_committed;
  bool have_last_committed;
  uint64_t write_due_ms;
  bool pending_current_book_restore;
  bool collecting_pending_current_book;
  std::string pending_current_folder;
  std::string pending_current_filename;
  int pending_current_position;
  bool pending_current_mobi_line_wrap_fix;
  int pending_current_style_font_size;
  int pending_current_style_line_spacing;
  int pending_current_style_paragraph_spacing;
  int pending_current_style_publisher_text_indent;
  int pending_current_style_publisher_block_margins;
  int pending_current_style_publisher_horizontal_margins;
  int pending_current_style_text_align;
  std::string pending_current_hyphenation;
  std::vector<uint16_t> pending_current_bookmarks;
  std::unordered_map<std::string, uint32_t> last_opened_by_book_key;
  SavedBookStateMap saved_state_by_book_key;
  std::string saved_bookmarks_key;
  void Init();
};
