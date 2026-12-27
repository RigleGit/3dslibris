#include "book/book_parse_deps.h"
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
#include <string>
#include <vector>

namespace mobi_page_cache {
namespace {

static const u32 kMobiPageCacheMagic = 0x4D504347U; // "MPCG"
// Skip the old indexed v27 as well: both layouts used incorrect font metrics.
static const u16 kMobiPageCacheVersion = 28;
#ifdef DSLIBRIS_HOST_TEST
static std::string g_host_test_cache_dir;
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

static std::string PathForParams(Book *book, const char *source,
                                 page_cache_utils::PageCacheLayoutParams params,
                                 bool line_wrap_fix_enabled) {
  params.variant_token = line_wrap_fix_enabled ? "1" : "0";
  params.variant_token += TextCacheVariant(book);
  params.variant_token += Kf8VariantSuffix(source);
  params.variant_token +=
      CapturePageCacheFontIdentity(book ? book->GetText() : NULL);
  return page_cache_utils::BuildPageCachePath(GetEffectiveCacheDir(), ".mpc",
                                              source, params);
}

} // namespace

std::string CachePath(Book *book,const char *source,const page_cache_utils::PageCacheLayoutParams &params) {
  return PathForParams(book, source, params,
                       book && book->GetMobiLineWrapFix());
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
      if(ok){if(!s.book->TryLoadMetadataFromCache()) s.book->SetTitle(title.c_str());s.Advance();}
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

#ifdef DSLIBRIS_HOST_TEST
void SetCacheDirForTest(const char *dir) {
  g_host_test_cache_dir = dir ? dir : "";
}

#endif

} // namespace mobi_page_cache
