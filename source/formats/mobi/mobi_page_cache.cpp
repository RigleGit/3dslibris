#include "book/book_parse_deps.h"
#include "formats/common/book_search_cache.h"
#include "formats/mobi/mobi_page_cache.h"

#include "book/book.h"
#include "book/page.h"
#include "book/page_buffer_utils.h"
#include "shared/debug_log.h"
#include "formats/common/page_cache_field_limits.h"
#include "formats/common/page_cache_utils.h"
#include "formats/mobi/mobi_kf8.h"
#include "shared/path_constants.h"

#include <3ds.h>
#include <new>
#include <memory>
#include <cerrno>
#include "formats/common/cache_memory_utils.h"
#include <string.h>
#include <sys/stat.h>
#include <string>
#include <vector>

namespace mobi_page_cache {
namespace {

static const u32 kMobiPageCacheMagic = 0x4D504347U; // "MPCG"
// Skip the old indexed v27 as well: both layouts used incorrect font metrics.
static const u16 kMobiPageCacheVersion = 28;
static const size_t kPageCacheIoBufferBytes = 262144;
// Bulk reads avoid per-record SD overhead for small books. Stream larger
// caches so the full serialized file does not coexist with decoded pages.
static const long kMaxBulkCacheLoadBytes = 16L * 1024L * 1024L;

#ifdef DSLIBRIS_HOST_TEST
static std::string g_host_test_cache_dir;
static long g_host_test_max_bulk_cache_load_bytes = -1;
#endif

struct MobiPageCacheHeader {
  u32 magic;
  u16 version;
  u16 title_len;
  u32 page_count;
  u32 chapter_count;
  u32 image_count;
  u8 toc_quality;
  u8 reserved0;
  u16 reserved1;
  u16 toc_direct;
  u16 toc_heuristic;
  u16 toc_unresolved;
};

static const std::string &GetEffectiveCacheDir() {
#ifdef DSLIBRIS_HOST_TEST
  if (!g_host_test_cache_dir.empty())
    return g_host_test_cache_dir;
#endif
  return paths::GetMobiCacheDir();
}

static long MaxBulkCacheLoadBytes() {
#ifdef DSLIBRIS_HOST_TEST
  if (g_host_test_max_bulk_cache_load_bytes >= 0)
    return g_host_test_max_bulk_cache_load_bytes;
#endif
  return kMaxBulkCacheLoadBytes;
}

// KF8-only books are translated into the MOBI markup (mobi_kf8), so their
// pages are keyed apart from the MOBI7 output of the same layout. The suffix
// is appended only for KF8 sources: every existing MOBI cache keeps its key.
// Bump the number when the translation changes the produced text.
static const char *Kf8VariantSuffix(const char *source) {
  return mobi_kf8::IsKf8File(source) ? ":kf8-1" : "";
}

static bool IsValidHeader(const MobiPageCacheHeader &hdr) {
  return hdr.magic == kMobiPageCacheMagic &&
         hdr.version == kMobiPageCacheVersion && hdr.page_count > 0 &&
         hdr.page_count <= 10000 && hdr.chapter_count <= 4000 &&
         hdr.image_count <= 65535 && hdr.title_len <= 1000;
}

static void EnsureCacheDirs() {
  static bool initialized = false;
  if (initialized)
    return;
  mkdir(paths::GetCacheBaseDir().c_str(), 0777);
  mkdir(GetEffectiveCacheDir().c_str(), 0777);
  initialized = true;
}

static std::string BuildCachePath(Book *book, const char *book_path,
                                  int pixel_size, int line_spacing,
                                  int paragraph_spacing, int paragraph_indent,
                                  int orientation, int margin_left,
                                  int margin_right, int margin_top,
                                  int margin_bottom, const char *regular_font,
                                  bool line_wrap_fix_enabled) {
  if (!book_path)
    return std::string();

  page_cache_utils::PageCacheLayoutParams params =
      page_cache_utils::BuildLayoutParams(
          book_path, pixel_size, line_spacing, paragraph_spacing,
          paragraph_indent, orientation, margin_left, margin_right, margin_top,
          margin_bottom, regular_font);
  params.variant_token = line_wrap_fix_enabled ? "1" : "0";
  params.variant_token +=
      std::string(":a") + (char)('0' + (book ? book->GetTextAlignMode() : 0));
  params.variant_token += page_cache_utils::CompositionVariantToken(
      book ? book->GetHyphenationPatternName() : std::string());
  if (book && !book->GetEbookImagesEnabled())
    params.variant_token += ":no-images";
  params.variant_token += Kf8VariantSuffix(book_path);

  params.variant_token += CapturePageCacheFontIdentity(book ? book->GetText() : NULL);
  return page_cache_utils::BuildPageCachePath(
      GetEffectiveCacheDir(), ".mpc", book_path, params);
}

static bool WritePagesFromBook(FILE *fp, Book *book,
                               uint16_t max_page_codepoints) {
  if (!fp || !book)
    return false;
  const u16 page_count = book->GetPageCount();
  for (u16 i = 0; i < page_count; i++) {
    Page *page = book->GetPage((int)i);
    const int length = page ? page->GetLength() : 0;
    if (length < 0 || (uint32_t)length > max_page_codepoints)
      return false;
    const uint16_t len16 = (uint16_t)length;
    if (fwrite(&len16, 1, sizeof(len16), fp) != sizeof(len16))
      return false;
    if (length > 0) {
      const u32 *buf = page->GetBuffer();
      if (!buf)
        return false;
      const size_t byte_count = (size_t)length * sizeof(u32);
      if (fwrite(buf, 1, byte_count, fp) != byte_count)
        return false;
    }
  }
  return true;
}

static bool ReadPagesIntoBook(page_cache_utils::BufReader *r, uint32_t count,
                              uint16_t max_page_codepoints, Book *book) {
  if (!r || !book)
    return false;

  book->ReservePageCapacity(count);

  for (uint32_t i = 0; i < count; i++) {
    uint16_t length = 0;
    if (!r->ReadRaw(&length, sizeof(length)) || length > max_page_codepoints)
      return false;

    page_buffer_utils::OwnedPageBuffer owned;
    if (length > 0) {
      owned.codepoints.resize(length);
      const size_t byte_count = (size_t)length * sizeof(uint32_t);
      if (!r->Remaining(byte_count))
        return false;
      memcpy(owned.codepoints.data(), r->cur, byte_count);
      r->cur += byte_count;
    }

    Page *page = book->AppendPage();
    page->AdoptBuffer(&owned);
  }
  return true;
}

static bool ReadPagesIntoBook(FILE *fp, uint32_t count,
                              uint16_t max_page_codepoints, Book *book) {
  if (!fp || !book)
    return false;

  book->ReservePageCapacity(count);

  for (uint32_t i = 0; i < count; i++) {
    uint16_t length = 0;
    if (fread(&length, 1, sizeof(length), fp) != sizeof(length) ||
        length > max_page_codepoints) {
      return false;
    }

    page_buffer_utils::OwnedPageBuffer owned;
    if (length > 0) {
      owned.codepoints.resize(length);
      const size_t byte_count = (size_t)length * sizeof(uint32_t);
      if (fread(owned.codepoints.data(), 1, byte_count, fp) != byte_count)
        return false;
    }

    Page *page = book->AppendPage();
    page->AdoptBuffer(&owned);
  }
  return true;
}

static std::vector<page_cache_utils::CachedChapter>
CollectCachedChapters(const std::vector<ChapterEntry> &chapters) {
  std::vector<page_cache_utils::CachedChapter> cached;
  cached.reserve(chapters.size());
  for (size_t i = 0; i < chapters.size(); i++) {
    const ChapterEntry &chapter = chapters[i];
    cached.push_back(page_cache_utils::CachedChapter(chapter.page, chapter.level,
                                                     chapter.title));
  }
  return cached;
}

static void AppendCachedChapters(
    Book *book,
    const std::vector<page_cache_utils::CachedChapter> &chapters) {
  if (!book)
    return;

  for (size_t i = 0; i < chapters.size(); i++) {
    const page_cache_utils::CachedChapter &chapter = chapters[i];
    if (chapter.page < book->GetPageCount())
      book->AddChapter(chapter.page, chapter.title, chapter.level);
  }
}

} // namespace

std::string CachePath(Book *book,const char *source,const page_cache_utils::PageCacheLayoutParams &params) {
  auto p=params;
  p.variant_token=book && book->GetMobiLineWrapFix() ? "1" : "0";
  p.variant_token += std::string(":a") + (char)('0' + (book ? book->GetTextAlignMode() : 0));
  p.variant_token += page_cache_utils::CompositionVariantToken(
      book ? book->GetHyphenationPatternName() : std::string());
  if (book && !book->GetEbookImagesEnabled()) p.variant_token+=":no-images";
  p.variant_token += Kf8VariantSuffix(source);
  p.variant_token += CapturePageCacheFontIdentity(book ? book->GetText() : NULL);
  return page_cache_utils::BuildPageCachePath(GetEffectiveCacheDir(),".mpc",source,p);
}
struct LegacyLoader::State {
  Book *book=NULL;
  FILE *fp=NULL;
  std::unique_ptr<char[]> buffer;
  MobiPageCacheHeader header;
  enum Phase { Header,Title,Pages,Search,Chapters,Images,Done } phase=Header;
  unsigned next=0;
  reflow_block_cache::Result result=reflow_block_cache::Pending;
  ~State() {if(fp) fclose(fp);}
  void Advance() {phase=(Phase)(phase+1);next=0;}
};
LegacyLoader::LegacyLoader():state_(NULL) {}
LegacyLoader::~LegacyLoader(){delete state_;}
reflow_block_cache::Result LegacyLoader::Begin(Book *book,const std::string &path) {
  delete state_;state_=new(std::nothrow) State;
  if(!state_) return reflow_block_cache::NoMemory;
  State &s=*state_;s.book=book;s.fp=fopen(path.c_str(),"rb");
  if(!s.fp) return s.result=errno==ENOENT ? reflow_block_cache::Missing : reflow_block_cache::IoError;
  size_t n=65536;s.buffer.reset(new(std::nothrow) char[n]);
  if(!s.buffer){n=16384;s.buffer.reset(new(std::nothrow) char[n]);}
  if(!s.buffer) return s.result=reflow_block_cache::NoMemory;
  if(setvbuf(s.fp,s.buffer.get(),_IOFBF,n)!=0) return s.result=reflow_block_cache::IoError;
  return s.result;
}
unsigned LegacyLoader::Progress() const {return state_ && state_->phase>=State::Pages ? state_->next : 0;}
unsigned LegacyLoader::Total() const {return state_ && state_->phase>=State::Pages ? state_->header.page_count : 0;}
reflow_block_cache::Result LegacyLoader::Step() {
  using namespace reflow_block_cache;
  if(!state_) return NoMemory;
  State &s=*state_;
  if(s.result!=Pending) return s.result;
  const u64 begin=osGetTime();
  unsigned operations=0;
  do {
    bool ok=true;
    if(s.phase==State::Header) {
      ok=fread(&s.header,1,sizeof(s.header),s.fp)==sizeof(s.header) && IsValidHeader(s.header);
      if(ok) {
        if(!cache_memory::HasHeadroom((size_t)s.header.page_count*sizeof(Page),512*1024)) return s.result=NoMemory;
        s.book->ReservePageCapacity(s.header.page_count);s.Advance();
      }
    } else if(s.phase==State::Title) {
      std::string title;ok=page_cache_utils::ReadRawString(s.fp,s.header.title_len,&title);
      if(ok){s.book->SetTitle(title.c_str());s.Advance();}
    } else if(s.phase==State::Pages || s.phase==State::Search) {
      if(s.next==s.header.page_count){s.Advance();continue;}
      u16 count=0;ok=fread(&count,1,2,s.fp)==2;
      const unsigned limit=s.phase==State::Pages ? 4096 : s.book->GetPage(s.next)->GetLength()+1;
      if(!ok || count>limit) return s.result=ferror(s.fp) ? IoError : Corrupt;
      if(!cache_memory::HasHeadroom(count*4,512*1024)) return s.result=NoMemory;
      std::vector<u32> words(count);ok=!count || fread(words.data(),4,count,s.fp)==count;
      if(ok && s.phase==State::Search && !page_search::Valid(words,s.book->GetPage(s.next)->GetLength())) ok=false;
      if(ok) {
        if(s.phase==State::Pages) {auto owned=page_buffer_utils::AdoptPageBuffer(&words);s.book->AppendPage()->AdoptBuffer(&owned);}
        else s.book->GetPage(s.next)->SetSearchEvents(words);
        ++s.next;
      }
    } else if(s.phase==State::Chapters) {
      if(s.next==s.header.chapter_count){s.Advance();continue;}
      u16 page=0;u8 level=0;std::string title;
      ok=fread(&page,1,2,s.fp)==2 && fread(&level,1,1,s.fp)==1 && page_cache_utils::ReadLengthPrefixedString16(s.fp,2048,true,&title) && page<s.header.page_count;
      if(ok){s.book->AddChapter(page,title,level);++s.next;}
    } else if(s.phase==State::Images) {
      if(s.next==s.header.image_count){s.Advance();continue;}
      std::string path;u8 follow=0;
      ok=page_cache_utils::ReadLengthPrefixedString16(s.fp,2048,false,&path) && fread(&follow,1,1,s.fp)==1;
      if(ok){const u16 id=s.book->RegisterInlineImage(path);s.book->SetInlineImageFollowTextLines(id,follow);++s.next;}
    } else {
      s.book->SetTocConfidence(s.header.toc_quality<=TOC_QUALITY_HEURISTIC ? (TocQuality)s.header.toc_quality : TOC_QUALITY_UNKNOWN,s.header.toc_direct,s.header.toc_heuristic,s.header.toc_unresolved);
      s.book->MarkMobiRenderSettingsApplied(s.book->GetMobiLineWrapFix());
      fclose(s.fp);s.fp=NULL;return s.result=Complete;
    }
    if(!ok) return s.result=ferror(s.fp) ? IoError : Corrupt;
  } while(++operations<32 && osGetTime()-begin<20);
  return Pending;
}

bool TryLoad(Book *book, const char *book_path,
             int pixel_size, int line_spacing,
             int paragraph_spacing, int paragraph_indent,
             int orientation, int margin_left, int margin_right,
             int margin_top, int margin_bottom,
             const char *regular_font,
             bool line_wrap_fix_enabled) {
  if (!book || !book_path)
    return false;
  EnsureCacheDirs();
  std::string cache_path =
      BuildCachePath(book, book_path, pixel_size, line_spacing,
                     paragraph_spacing, paragraph_indent, orientation,
                     margin_left, margin_right, margin_top, margin_bottom,
                     regular_font, line_wrap_fix_enabled);
  if (cache_path.empty())
    return false;

  FILE *fp = fopen(cache_path.c_str(), "rb");
  if (!fp)
    return false;
  setvbuf(fp, NULL, _IOFBF, kPageCacheIoBufferBytes);
  if (fseek(fp, 0, SEEK_END) != 0) {
    fclose(fp);
    return false;
  }
  long file_size_long = ftell(fp);
  if (file_size_long <= (long)sizeof(MobiPageCacheHeader)) {
    fclose(fp);
    remove(cache_path.c_str());
    return false;
  }
  rewind(fp);

  MobiPageCacheHeader hdr;
  if (fread(&hdr, 1, sizeof(hdr), fp) != sizeof(hdr) ||
      !IsValidHeader(hdr)) {
    fclose(fp);
    remove(cache_path.c_str());
    return false;
  }

  std::string title;
  if (!page_cache_utils::ReadRawString(fp, hdr.title_len, &title)) {
    fclose(fp);
    remove(cache_path.c_str());
    return false;
  }

  const bool use_stream_load = file_size_long > MaxBulkCacheLoadBytes();
  bool ok = true;

  if (use_stream_load) {
#ifdef DSLIBRIS_DEBUG
    if (book->GetStatusReporter()) {
      DBG_LOGF(book->GetStatusReporter(),
               "MOBI cache load: stream large cache size=%ld path=%s",
               file_size_long, cache_path.c_str());
    }
#endif
    ok = ReadPagesIntoBook(fp, hdr.page_count,
                           page_cache_limits::kPageMaxBytes, book);
    if (ok) ok = book_search_cache::Read(fp, book);

    if (ok) {
      std::vector<page_cache_utils::CachedChapter> chapters;
      ok = page_cache_utils::ReadChapters(
          fp, hdr.chapter_count, page_cache_limits::kChapterTitleMaxBytes,
          &chapters);
      if (ok)
        AppendCachedChapters(book, chapters);
    }

    if (ok) {
      for (u32 i = 0; i < hdr.image_count; i++) {
        std::string imgpath;
        if (!page_cache_utils::ReadLengthPrefixedString16(
                fp, page_cache_limits::kPathMaxBytes, false, &imgpath)) {
          ok = false;
          break;
        }
        u8 follow_lines = 0;
        if (fread(&follow_lines, 1, sizeof(follow_lines), fp) !=
            sizeof(follow_lines)) {
          ok = false;
          break;
        }
        u16 image_id = book->RegisterInlineImage(imgpath);
        book->SetInlineImageFollowTextLines(image_id, follow_lines);
      }
    }

    fclose(fp);
    fp = NULL;
  } else {
    std::vector<uint8_t> file_buf((size_t)file_size_long);
    memcpy(file_buf.data(), &hdr, sizeof(hdr));
    if (hdr.title_len > 0)
      memcpy(file_buf.data() + sizeof(hdr), title.data(), hdr.title_len);
    const size_t remaining =
        file_buf.size() - (sizeof(hdr) + (size_t)hdr.title_len);
    if (remaining > 0 &&
        fread(file_buf.data() + sizeof(hdr) + hdr.title_len, 1, remaining,
              fp) != remaining) {
      fclose(fp);
      remove(cache_path.c_str());
      return false;
    }
    fclose(fp);
    fp = NULL;

    page_cache_utils::BufReader reader(file_buf.data(), file_buf.size());
    MobiPageCacheHeader skip_hdr;
    std::string skip_title;
    if (!reader.ReadRaw(&skip_hdr, sizeof(skip_hdr)) ||
        !page_cache_utils::ReadRawString(&reader, skip_hdr.title_len,
                                         &skip_title)) {
      remove(cache_path.c_str());
      return false;
    }

    ok = ReadPagesIntoBook(&reader, hdr.page_count,
                           page_cache_limits::kPageMaxBytes, book);
    if (ok) ok = book_search_cache::Read(&reader, book);

    if (ok) {
      std::vector<page_cache_utils::CachedChapter> chapters;
      ok = page_cache_utils::ReadChapters(
          &reader, hdr.chapter_count, page_cache_limits::kChapterTitleMaxBytes,
          &chapters);
      if (ok)
        AppendCachedChapters(book, chapters);
    }

    if (ok) {
      for (u32 i = 0; i < hdr.image_count; i++) {
        std::string imgpath;
        if (!page_cache_utils::ReadLengthPrefixedString16(
                &reader, page_cache_limits::kPathMaxBytes, false, &imgpath)) {
          ok = false;
          break;
        }
        u8 follow_lines = 0;
        if (!reader.ReadRaw(&follow_lines, sizeof(follow_lines))) {
          ok = false;
          break;
        }
        u16 image_id = book->RegisterInlineImage(imgpath);
        book->SetInlineImageFollowTextLines(image_id, follow_lines);
      }
    }
  }
  if (!ok) {
    if (fp)
      fclose(fp);
    book->Close();
    remove(cache_path.c_str());
    return false;
  }

  if (!title.empty())
    book->SetTitle(title.c_str());

  TocQuality q = TOC_QUALITY_UNKNOWN;
  if (hdr.toc_quality <= TOC_QUALITY_HEURISTIC)
    q = (TocQuality)hdr.toc_quality;
  book->SetTocConfidence(q, hdr.toc_direct, hdr.toc_heuristic,
                         hdr.toc_unresolved);
  book->MarkMobiRenderSettingsApplied(line_wrap_fix_enabled);
  return true;
}

void Save(Book *book, const char *book_path,
          int pixel_size, int line_spacing,
          int paragraph_spacing, int paragraph_indent,
          int orientation, int margin_left, int margin_right,
          int margin_top, int margin_bottom,
          const char *regular_font,
          bool line_wrap_fix_enabled) {
  if (!book || !book_path || book->GetPageCount() == 0)
    return;
#ifdef DSLIBRIS_DEBUG
  IStatusReporter *r_timing = book->GetStatusReporter();
  u64 t0_save = osGetTime();
#endif
  EnsureCacheDirs();
  std::string cache_path =
      BuildCachePath(book, book_path, pixel_size, line_spacing,
                     paragraph_spacing, paragraph_indent, orientation,
                     margin_left, margin_right, margin_top, margin_bottom,
                     regular_font, line_wrap_fix_enabled);
  if (cache_path.empty())
    return;

  const char *title_c = book->GetTitle();
  std::string title = title_c ? title_c : "";
  title = page_cache_utils::ClampString(title, page_cache_limits::kTitleMaxBytes);
  const std::vector<ChapterEntry> &chapters = book->GetChapters();
  const std::vector<page_cache_utils::CachedChapter> cached_chapters =
      CollectCachedChapters(chapters);

  MobiPageCacheHeader hdr;
  memset(&hdr, 0, sizeof(hdr));
  hdr.magic = kMobiPageCacheMagic;
  hdr.version = kMobiPageCacheVersion;
  hdr.title_len = (u16)title.size();
  hdr.page_count = (u32)book->GetPageCount();
  hdr.chapter_count = (u32)cached_chapters.size();
  hdr.image_count = book->GetInlineImageCount();
  hdr.toc_quality = (u8)book->GetTocQuality();
  hdr.toc_direct = book->GetTocDirectCount();
  hdr.toc_heuristic = book->GetTocHeuristicCount();
  hdr.toc_unresolved = book->GetTocUnresolvedCount();

  FILE *fp = fopen(cache_path.c_str(), "wb");
  if (!fp)
    return;
  setvbuf(fp, NULL, _IOFBF, kPageCacheIoBufferBytes);

  bool ok = fwrite(&hdr, 1, sizeof(hdr), fp) == sizeof(hdr);
  if (ok)
    ok = page_cache_utils::WriteRawString(fp, title);

  if (ok)
    ok = WritePagesFromBook(fp, book, page_cache_limits::kPageMaxBytes);
  if (ok) ok = book_search_cache::Write(fp, book);

  if (ok)
    ok = page_cache_utils::WriteChapters(fp, cached_chapters,
                                         page_cache_limits::kChapterTitleMaxBytes);

  if (ok) {
    u32 img_count = book->GetInlineImageCount();
    for (u32 i = 0; i < img_count; i++) {
      const std::string *imgpath = book->GetInlineImagePath((u16)i);
      if (!imgpath || imgpath->empty()) {
        ok = false;
        break;
      }
      if (!page_cache_utils::WriteLengthPrefixedString16(
              fp, *imgpath, page_cache_limits::kPathMaxBytes, false)) {
        ok = false;
        break;
      }
      const u8 follow_lines = book->GetInlineImageFollowTextLines((u16)i);
      if (fwrite(&follow_lines, 1, sizeof(follow_lines), fp) !=
          sizeof(follow_lines)) {
        ok = false;
        break;
      }
    }
  }

  if (fclose(fp) != 0)
    ok = false;
  if (!ok)
    remove(cache_path.c_str());
#ifdef DSLIBRIS_DEBUG
  DBG_LOGF(r_timing, "MOBI cache save: done ok=%d ms=%u pages=%d",
           (int)ok, (unsigned)(osGetTime() - t0_save), (int)book->GetPageCount());
#endif
}

void SavePending(Book *book) {
  if (!book || !book->HasPendingMobiPageCacheSave())
    return;

  const char *folder = book->GetFolderName();
  const char *file = book->GetFileName();
  if (!folder || !*folder || !file || !*file) {
    book->SetPendingMobiPageCacheSave(false);
    return;
  }

  std::string path(folder);
  path.push_back('/');
  path += file;

  const Book::MobiCacheSaveParams &p = book->GetMobiCacheSaveParams();
  Save(book, path.c_str(), p.pixel_size, p.line_spacing,
       p.paragraph_spacing, p.paragraph_indent, p.orientation, p.margin_left,
       p.margin_right, p.margin_top, p.margin_bottom,
       p.regular_font.empty() ? NULL : p.regular_font.c_str(),
       p.line_wrap_fix_enabled);

  book->SetPendingMobiPageCacheSave(false);
}

#ifdef DSLIBRIS_HOST_TEST
void SetCacheDirForTest(const char *dir) {
  g_host_test_cache_dir = dir ? dir : "";
}

void SetMaxBulkCacheLoadBytesForTest(long bytes) {
  g_host_test_max_bulk_cache_load_bytes = bytes;
}
#endif

} // namespace mobi_page_cache
