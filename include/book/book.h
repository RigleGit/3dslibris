/*
    3dslibris - book.h
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Summary:
    - Core book domain model for metadata, pages, chapters, bookmarks, and parse/runtime state.
    - Tracks source path, format, reading position, TOC confidence, and layout/cache state.
    - Exposes shared helpers used across reflowable formats and fixed-layout backends
      (MuPDF/CBZ), including inline-image and chapter-anchor bookkeeping.
*/

#pragma once

#include "book/book_context.h"
#include "book/inline_image_layout.h"
#include "formats/common/image_buffer.h"
#include "formats/common/zip_image_batch_probe.h"
#include "shared/hyphenation.h"
#include "reader/back_stack.h"
#include "shared/app_flow_utils.h"
#include <3ds.h>
#include <list>
#include <stddef.h>
#include <string>
#include <unordered_map>
#include <vector>

class IStatusReporter;
class Page;
class Text;
class Prefs;
struct CbzPageEntry;
class CbzArchiveReader;
class DjvuDocument;
struct fz_context;
struct fz_document;
struct fz_display_list;
struct fz_outline;
namespace epub_page_cache { class StreamWriter; }
namespace reflow_block_cache {
enum Result : int;
enum Prefetch : int;
class Reader;
class Writer;
}
namespace book_meta_cache { class Index; }

struct ChapterEntry
{
  u16 page; // page index where chapter starts
  u8 level; // toc nesting depth (0 = top-level)
  std::string title;
};

enum TocQuality
{
  TOC_QUALITY_UNKNOWN = 0,
  TOC_QUALITY_STRONG,
  TOC_QUALITY_MIXED,
  TOC_QUALITY_HEURISTIC
};

//! Encapsulates metadata and Page vector for a single book.

//! Bookmarks are in here too.
//! App maintains a vector of Book to represent the available library.

class Book
{
public:
  struct MuPdfState;
  struct CbzState;
  struct ReflowWorkerState;
  struct InlineImageEntry
  {
    std::string path;
    bool metadata_probed;
    bool metadata_ok;
    int source_width;
    int source_height;
    u8 follow_text_lines;

    InlineImageEntry()
        : metadata_probed(false), metadata_ok(false), source_width(0),
          source_height(0), follow_text_lines(0) {}
  };

  struct InlineImageCacheEntry
  {
    u16 image_id;
    u16 screen_h;
    u16 bg565;
    u8 layout_mode;
    u16 width;
    u16 height;
    image_memory::Pixels pixels;  // ARGB8888 when transparency needs live composition
    image_memory::Buffer<u16> opaque_pixels;
    size_t ByteSize() const {
      return pixels.size() * sizeof(u32) + opaque_pixels.size() * sizeof(u16);
    }
  };

private:
  friend class reflow_block_cache::Writer;
  friend class reflow_block_cache::Reader;
  epub_page_cache::StreamWriter *epub_cache_save_writer_;
  reflow_block_cache::Reader *reflow_cache_reader_;
  int reflow_pending_position_;
  std::string filename;
  std::string foldername;
  std::string title;
  std::string author;
  std::string series;
  std::string language;
  std::string publisher;
  std::string published;
  std::string subjects;
  std::string description;
  std::string browser_display_name_cache;
  std::string browser_folder_path;
  std::string browser_folder_display_name;
  mutable std::string browser_folder_cover_path;
  mutable bool browser_folder_cover_checked_ = false;
  bool browser_display_name_cached;
  bool browser_folder_entry;
  int position;             //! as page index.
  float eta_ms_per_page_;
  u32 eta_last_adjacent_turn_ms_;
  u16 eta_samples_;
  uint32_t last_opened_time; //! Unix timestamp of last open; 0 if never opened.
  std::list<u16> bookmarks; //! as page indices.
  reader::BackStack nav_back_stack_;
  std::vector<ChapterEntry> chapters;
  std::vector<InlineImageEntry> inline_images;
  std::unordered_map<std::string, u16> inline_image_path_index;
  std::vector<std::string> inline_link_hrefs;
  std::unordered_map<std::string, u16> inline_link_href_index;
  std::unordered_map<std::string, u16> chapter_anchor_pages;
  std::unordered_map<std::string, u16> chapter_doc_start_pages;
  std::unordered_map<std::string, image_memory::Bytes> fb2_inline_images;
  void *inline_image_probe_uf; // Borrowed while the parser owns its ZIP handle.
  void *inline_image_read_uf_ = NULL; // Lazy, owned until Close/ClearInlineImages.
  void *GetInlineImageReadZip();
  bool inline_image_zip_index_built;
  std::unordered_map<std::string, unsigned long> inline_image_zip_offsets;
  // Dimensions of every raster image, probed in one sequential pass (EPUB).
  zip_image_batch::DimMap inline_image_batch_dims_;
  bool inline_image_batch_done_ = false;
  void RunInlineImageBatchProbe();
  bool mobi_inline_index_ready;
  u32 mobi_first_image_index;
  image_memory::Buffer<u32> mobi_record_offsets;
  size_t fb2_inline_images_bytes;
  std::list<InlineImageCacheEntry> inline_image_cache;
  size_t inline_image_cache_bytes;
  TocQuality toc_quality;
  u16 toc_direct_count;
  u16 toc_heuristic_count;
  u16 toc_unresolved_count;
  // TODO: Modernize owned raw buffers/objects here (pages, coverPixels) once the
  // remaining callers are ready, ideally moving Page ownership to std::unique_ptr
  // and the cover thumbnail buffer to a safer RAII container.
  std::vector<Page *> pages; //! Owned page objects for the current parsed/open book.
  MuPdfState *mupdf_state;
  CbzState *cbz_state;
  ReflowWorkerState *reflow_worker_state;
  BookContext ctx;
  unsigned int layout_revision;
  unsigned int open_session_id_;
  bool open_abort_requested_;
  bool ebook_images_enabled;
  int focused_inline_link_index;

  void ClearInlineImageCache();
  bool LoadInlineImageSource(u16 image_id, image_memory::Bytes *out,
                             std::string *resolved_path = nullptr);
  bool EnsureInlineImageMetadata(u16 image_id, InlineImageMetadata *out);
  void ResetMuPdfState();
  void ResetCbzState();
  void ResetReflowWorkerState();

  // TODO: Gradually reduce public mutable runtime state here by moving frequently
  // coupled flags behind narrower helpers/getters once the current refactor settles.
public:
  //! Cover thumbnail for library grid (RGB565, scaled to fit)
  u16 *coverPixels; //! Owned RGB565 cover thumbnail buffer.
  int coverWidth;
  int coverHeight;
  std::string coverImagePath; //! path inside EPUB zip
  uint8_t coverAttempts;      // 0=never tried; incremented on failure; capped at kCoverMaxAttempts
  uint64_t coverRetryAfterMs;
  bool metadataIndexTried;
  bool metadataIndexed;
  bool tocResolveTried;
  bool tocResolved;
  bool epub_page_cache_save_pending;
  struct EpubCacheSaveParams
  {
    int pixel_size;
    int line_spacing;
    int paragraph_spacing;
    int paragraph_indent;
    int orientation;
    int margin_left;
    int margin_right;
    int margin_top;
    int margin_bottom;
    std::string regular_font;
    EpubCacheSaveParams()
        : pixel_size(0), line_spacing(0), paragraph_spacing(0),
          paragraph_indent(0), orientation(0), margin_left(0), margin_right(0),
          margin_top(0), margin_bottom(0) {}
  };
  EpubCacheSaveParams epub_cache_save_params;
  bool mobi_page_cache_save_pending;
  struct MobiCacheSaveParams
  {
    int pixel_size;
    int line_spacing;
    int paragraph_spacing;
    int paragraph_indent;
    int orientation;
    int margin_left;
    int margin_right;
    int margin_top;
    int margin_bottom;
    std::string regular_font;
    bool line_wrap_fix_enabled;
    MobiCacheSaveParams()
        : pixel_size(0), line_spacing(0), paragraph_spacing(0),
          paragraph_indent(0), orientation(0), margin_left(0), margin_right(0),
          margin_top(0), margin_bottom(0), line_wrap_fix_enabled(false) {}
  };
  MobiCacheSaveParams mobi_cache_save_params;
  //! Per-book opt-in for collapsing visually hard-wrapped MOBI prose.
  bool mobi_line_wrap_fix;
  //! Remembers which wrap-fix state produced the currently cached pages.
  bool parsed_with_mobi_line_wrap_fix;
  int style_font_size_override;
  int style_line_spacing_override;
  int style_paragraph_spacing_override;
  int style_publisher_text_indent_override;
  int style_publisher_block_margins_override;
  int style_publisher_horizontal_margins_override;
  int style_text_align_override;
  //! "" = automatic (book language), "off", or a pattern name such as "en-gb".
  std::string hyphenation_override_;
  //! Patterns loaded for hyphenator_pattern_; nullptr if that failed.
  hyphenation::Hyphenator *hyphenator_ = nullptr;
  std::string hyphenator_pattern_;

  Book(const BookContext &ctx);
  ~Book();
  Book(const Book &) = delete;
  Book &operator=(const Book &) = delete;
  format_t format;
  // Word processor documents: a line that starts in a superscript or subscript
  // is measured for alignment at the text's size, not the script's.
  bool measure_lines_at_text_size;
  IStatusReporter *GetStatusReporter();
  Text *GetText();
  Prefs *GetPrefs();
  int GetParagraphSpacing();
  int GetParagraphIndent();
  int GetStyleFontSizeOverride() const;
  void SetStyleFontSizeOverride(int value);
  int GetStyleLineSpacingOverride() const;
  void SetStyleLineSpacingOverride(int value);
  bool GetPublisherTextIndentEnabled() const;
  bool GetPublisherBlockMarginsEnabled() const;
  bool GetPublisherHorizontalMarginsEnabled() const;
  //! Effective alignment mode: 0 editorial, 1 left, 2 justify.
  int GetTextAlignMode() const;
  //! True when hyphenation follows the book language and it is not known yet.
  bool HyphenationNeedsLanguage() const;
  //! Effective pattern name ("es", "en-us", ...): the per-book override, or the
  //! book language when automatic. "" when hyphenation is off or the language is
  //! unknown/unsupported. Part of the page-cache key.
  std::string GetHyphenationPatternName() const;
  //! Lazily loaded patterns for GetHyphenationPatternName(); nullptr when that
  //! is empty or the .hyb file is missing. Freed by Close().
  const hyphenation::Hyphenator *GetHyphenator();
  const std::string &GetHyphenationOverride() const;
  void SetHyphenationOverride(const std::string &value);
  int GetStyleTextAlignOverride() const;
  void SetStyleTextAlignOverride(int value);
  bool GetEbookImagesEnabled() const;
  void CaptureEbookImageSetting();
  int GetStyleParagraphSpacingOverride() const;
  void SetStyleParagraphSpacingOverride(int value);
  int GetStylePublisherTextIndentOverride() const;
  void SetStylePublisherTextIndentOverride(int value);
  int GetStylePublisherBlockMarginsOverride() const;
  void SetStylePublisherBlockMarginsOverride(int value);
  int GetStylePublisherHorizontalMarginsOverride() const;
  void SetStylePublisherHorizontalMarginsOverride(int value);
  int GetOrientation();
  bool DrawBottomGradientBackground();
  void DrawTopGradientBackground();
  void NotifySpineProgress(unsigned done, unsigned total);
  inline const std::string &GetAuthor() const { return author; }
  inline const std::string &GetSeries() const { return series; }
  inline const std::string &GetLanguage() const { return language; }
  inline const std::string &GetPublisher() const { return publisher; }
  inline const std::string &GetPublished() const { return published; }
  inline const std::string &GetSubjects() const { return subjects; }
  inline const std::string &GetDescription() const { return description; }
  inline uint32_t GetLastOpenedTime() const { return last_opened_time; }
  inline void SetLastOpenedTime(uint32_t t) { last_opened_time = t; }
  inline bool HasBrowserDisplayNameCache() const
  {
    return browser_display_name_cached;
  }
  inline const std::string &GetBrowserDisplayNameCache() const
  {
    return browser_display_name_cache;
  }
  inline void SetBrowserDisplayNameCache(const std::string &name)
  {
    browser_display_name_cache = name;
    browser_display_name_cached = true;
  }
  inline void ClearBrowserDisplayNameCache()
  {
    browser_display_name_cache.clear();
    browser_display_name_cached = false;
  }
  inline bool IsBrowserFolder() const { return browser_folder_entry; }
  void SetBrowserFolderEntry(const std::string &path,
                             const std::string &display_name,
                             const std::string &cover_path);
  inline const std::string &GetBrowserFolderPath() const
  {
    return browser_folder_path;
  }
  inline const std::string &GetBrowserFolderDisplayName() const
  {
    return browser_folder_display_name;
  }
  const std::string &GetBrowserFolderCoverPath() const;
  inline TocQuality GetTocQuality() const { return toc_quality; }
  inline u16 GetTocDirectCount() const { return toc_direct_count; }
  inline u16 GetTocHeuristicCount() const { return toc_heuristic_count; }
  inline u16 GetTocUnresolvedCount() const { return toc_unresolved_count; }
  inline void SetTocConfidence(TocQuality quality, u16 direct, u16 heuristic,
                               u16 unresolved)
  {
    toc_quality = quality;
    toc_direct_count = direct;
    toc_heuristic_count = heuristic;
    toc_unresolved_count = unresolved;
  }
  inline void ClearTocConfidence()
  {
    toc_quality = TOC_QUALITY_UNKNOWN;
    toc_direct_count = 0;
    toc_heuristic_count = 0;
    toc_unresolved_count = 0;
  }
  std::list<u16> &GetBookmarks();
  const std::list<u16> &GetBookmarks() const;
  const std::vector<ChapterEntry> &GetChapters() const;
  u16 RegisterInlineLinkHref(const std::string &href);
  const std::string *GetInlineLinkHref(u16 id) const;
  u32 GetInlineLinkHrefCount() const;
  void ClearInlineLinks();
  u16 RegisterInlineImage(const std::string &path);
  void AddChapterAnchor(const std::string &docpath,
                        const std::string &anchor_id);
  void SetChapterAnchorPage(const std::string &href, u16 page);
  bool FindChapterAnchorPage(const std::string &href, u16 *page_out) const;
  size_t GetChapterAnchorCount() const;
  const std::unordered_map<std::string, u16> &GetChapterAnchorPages() const;
  void ClearChapterAnchors();
  void SetChapterDocStartPage(const std::string &docpath, u16 page);
  bool FindChapterDocStartPage(const std::string &href, u16 *page_out) const;
  const std::unordered_map<std::string, u16> &GetChapterDocStartPages() const;
  void ClearChapterDocStartPages();
  const std::string *GetInlineImagePath(u16 id) const;
  u32 GetInlineImageCount() const;
  // Original compressed resource, using the existing format limits/resolver.
  bool ReadInlineImageSource(u16 id, image_memory::Bytes *bytes) {
    return LoadInlineImageSource(id, bytes);
  }
  bool GetInlineImageMetadata(u16 id, InlineImageMetadata *out);
  void SetInlineImageFollowTextLines(u16 id, u8 lines);
  u8 GetInlineImageFollowTextLines(u16 id) const;
  void ClearInlineImages();
  void SetInlineImageProbeZip(void *uf);
  bool StoreFb2InlineImage(const std::string &id,
                           const std::string &base64_data);
  // Authored width belongs to this occurrence; 0 is unconstrained.
  bool PlanInlineImageLayout(Text *ts, u16 image_id, int current_screen,
                             int pen_x, int pen_y, bool line_began,
                             InlineImageContext image_context,
                             InlineImageLayoutPlan *out,
                             int author_max_width_override = 0);
  bool DrawInlineImage(Text *ts, u16 image_id,
                       const InlineImageLayoutPlan *plan = NULL,
                       int current_screen = -1,
                       u8 align_mode = 0,
                       InlineImageDrawBounds *draw_bounds = NULL);
  void AddChapter(u16 page, const std::string &title, u8 level = 0);
  void ClearChapters();
  int GetFocusedInlineLinkIndex() const;
  void SetFocusedInlineLinkIndex(int index);
  void ClearFocusedInlineLink();
  bool IsPdf() const;
  bool IsCbz() const;
  bool IsFixedLayout() const;
  const char *GetFixedLayoutLabel() const;
  bool UsesTextLayoutSettings() const;
  bool SupportsBookmarks() const;
  // Populates title/author/coverImagePath from the disk cache without
  // falling through to a full parse on a miss. Returns true on cache hit.
  bool TryLoadMetadataFromCache(book_meta_cache::Index *index = NULL);
  const char *GetFileName(void);
  const char *GetFolderName(void);
  Page *GetPage();
  Page *GetPage(int i);
  u16 GetPageCount();
  int GetPosition(void);
  const char *GetTitle();
  void SetAuthor(const std::string &s);
  void SetSeries(const std::string &s);
  void SetLanguage(const std::string &s);
  void SetPublisher(const std::string &s);
  void SetPublished(const std::string &s);
  void SetSubjects(const std::string &s);
  void SetDescription(const std::string &s);
  void SetFileName(const char *filename);
  void SetFolderName(const std::string &foldername);
  void SetFolderName(const char *foldername);
  void SetFolderName(std::string &foldername);
  void SetPage(u16 index);
  void SetPosition(int pos);
  void ResetReadingPaceEstimate();
  bool HasReadingPaceEstimate() const;
  int EstimateRemainingBookMinutes() const;
  int EstimateRemainingChapterMinutes() const;
  void SetTitle(const char *title);
  Page *AppendPage();
  void ReservePageCapacity(size_t incoming_pages);
  void DrawCurrentMuPdfView(Text *ts);
  void DrawCurrentCbzView(Text *ts);
  // Resets Book state before a sync or async open. Public because both
  // book_parser::Open() and the async reflow path call it directly.
  void PrepareForOpen();
  void InitMuPdfView(u16 page_count, fz_context *ctx, fz_document *doc,
                     fz_outline *outline, bool is_new_3ds,
                     app_flow_utils::MuPdfDocumentKind document_kind);
  void InitCbzView(const std::string &archive_path,
                   const std::vector<CbzPageEntry> &entries,
                   bool is_new_3ds, CbzArchiveReader *reader = NULL,
                   DjvuDocument *djvu = NULL);
  // HOME/APT-sensitive worker lifecycle. Kept on Book until fixed-layout
  // worker ownership is split safely.
  void SuspendFixedLayoutWorkers();
  void ResumeFixedLayoutWorkers();
  // Drop MuPDF bitmap caches, adjacent-slot display lists, and the inline
  // image cache so the HOME menu has room to allocate. Called from the APT
  // suspend path. Bitmaps regenerate on resume from the live fz_document.
  void ReleaseMuPdfMemoryForSuspend();
  void SetCbzViewportInteraction(bool active);
  void ResetCbzViewport();
  bool ChangeCbzZoom(int delta);
  bool MoveCbzViewportToPreview(int touch_x, int touch_y);
  bool TranslateCbzViewport(float dx, float dy);
  bool JumpCbzChapter(int delta);
  bool HasPendingCbzDeferredWork() const;
  u32 GetCbzDeferredDelayMs() const;
  bool PumpDeferredCbzWork(u32 budget_ms);
  void CancelCbzDeferredWork();
  void ResetCbzTransientViewState(bool restart_worker = false);
  void SetMuPdfViewportInteraction(bool active);
  void ResetMuPdfViewport();
  bool ChangeMuPdfZoom(int delta);
  bool MoveMuPdfViewportToPreview(int touch_x, int touch_y);
  bool TranslateMuPdfViewport(float dx, float dy);
  bool JumpMuPdfChapter(int delta);
  void PrefetchAdjacentMuPdfPage();
  bool HasPendingMuPdfDeferredWork() const;
  u32 GetMuPdfDeferredDelayMs() const;
  bool PumpDeferredMuPdfWork(u32 budget_ms);
  void CancelMuPdfIncrementalRender();
  void Close();
  void IndexHTML();
  int ParseHTML();
  bool SupportsAsyncReflowOpen() const;
  bool StartAsyncReflowOpen(unsigned int session_id = 0);
  bool PumpAsyncReflowOpen();
  bool IsAsyncReflowOpenPending() const;
  u8 ConsumeAsyncReflowOpenResult();
  void CancelAsyncReflowOpen();
  // APT-suspend safe shutdown: signal-only, no join. Resume completes via
  // FinishShutdownReflowWorker(). See reflow_worker.cpp for the rationale —
  // blocking joins inside HandleAppletSuspend risk HOME menu acknowledgment
  // timeout. Do NOT call CancelAsyncReflowOpen() from the suspend path.
  void SignalReflowWorkerShutdown();
  void FinishShutdownReflowWorker();
  void FlushPendingCacheSaves();
  bool StartReflowPageCache(const std::string &path, size_t budget);
  bool AdoptPreparedReflowPageCache(reflow_block_cache::Reader *reader);
  reflow_block_cache::Result GetReflowPageCacheResult() const;
  void TrimReflowPageCache();
  int AdvanceReflowPageCache(); // 1 pending, 0 ready, -1 failed; main thread
                              // only.
  bool HasReflowPageCache() const;
  bool IsReflowPageReady(unsigned page) const;
  bool RequestReflowPage(unsigned page);
  // Idle prefetch of `page` (see reflow_block_cache::Reader::PrefetchResident).
  reflow_block_cache::Prefetch PrefetchReflowPage(unsigned page);
  void CancelReflowPageRequest();
  bool HasPendingReflowNavigation() const;
  bool HasPendingReflowPageRead() const;
  bool IsReflowPageCacheCorrupt() const;
  void InvalidateReflowPageCacheFile();
  unsigned ReflowPageLinkCount(unsigned page);
  void PumpPendingEpubPageCacheSave();
  void CancelPendingEpubPageCacheSave();
  bool HasPendingEpubPageCacheSave() const;
  void SetPendingEpubPageCacheSave(bool pending);
  void SetPendingEpubPageCacheSaveWithParams(
      int pixel_size, int line_spacing, int paragraph_spacing,
      int paragraph_indent, int orientation,
      int margin_left, int margin_right, int margin_top, int margin_bottom,
      const char *regular_font);
  const EpubCacheSaveParams &GetEpubCacheSaveParams() const;
  bool HasPendingMobiPageCacheSave() const;
  void SetPendingMobiPageCacheSave(bool pending);
  void SetPendingMobiPageCacheSaveWithParams(
      int pixel_size, int line_spacing, int paragraph_spacing,
      int paragraph_indent, int orientation,
      int margin_left, int margin_right, int margin_top, int margin_bottom,
      const char *regular_font, bool line_wrap_fix_enabled);
  const MobiCacheSaveParams &GetMobiCacheSaveParams() const;
  void ResetCbzFailureState();
  bool IsMobiFile() const;
  bool GetMobiLineWrapFix() const;
  void SetMobiLineWrapFix(bool enabled);
  void MarkMobiRenderSettingsApplied(bool enabled);
  bool NeedsMobiRenderRefresh() const;
  unsigned int GetLayoutRevision() const;
  void SetLayoutRevision(unsigned int revision);
  // Pages left by link/TOC jumps; cleared when the page numbering changes.
  reader::BackStack &GetNavBackStack() { return nav_back_stack_; }
  const reader::BackStack &GetNavBackStack() const { return nav_back_stack_; }
  unsigned int GetOpenSessionId() const;
  void SetOpenSessionId(unsigned int session_id);
  bool IsOpenAbortRequested() const;
  void RequestAbortOpen();
  void ClearOpenAbortRequest();
};
