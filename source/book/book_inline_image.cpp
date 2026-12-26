#include "formats/common/epub_parse_perf.h"
/*
    3dslibris - book_inline_image.cpp
    New module for the 3DS port by Rigle.

    Summary:
    - Decodes inline images referenced by EPUB/FB2 content.
    - Maintains bounded caches for decoded/scaled image payloads.
    - Provides safe limits for image bytes/dimensions on 3DS memory budget.
*/

#include "book/book.h"
#include "formats/epub/epub_relayout_memo_utils.h"
#include "formats/common/reflow_block_cache.h"
#include "shared/screen_dimensions.h"

#include "book/inline_image_page_layout_utils.h"
#include "book/inline_image_screen_layout.h"
#include "formats/common/image_base64_utils.h"
#include "shared/debug_log.h"
#include "formats/common/epub_image_utils.h"
#include "formats/common/raster_image_decode.h"
#include "formats/mobi/mobi.h"
#include "formats/mobi/mobi_cover_utils.h"
#include "formats/mobi/mobi_record_scan.h"
#include "shared/orientation_utils.h"
#include "shared/path_constants.h"
#include "shared/status_reporter.h"
#include "stb_image.h"
#include "formats/common/image_probe_utils.h"
#include "shared/string_utils.h"
#include "ui/text.h"
#include "minizip/unzip.h"
#include <algorithm>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <utility>
#include "shared/zip_buffered_open.h"


namespace {
static const size_t kInlineImageCacheMaxBytes = 1024 * 1024;
static const size_t kInlineImageCacheMaxEntries = 64;
static const size_t kFb2InlineImageMaxBytes = 4 * 1024 * 1024;
static const size_t kFb2InlineImageMaxTotalBytes = 12 * 1024 * 1024;
static const size_t kEpubInlineImageMaxBytes = 4 * 1024 * 1024;
static const size_t kEpubInlineImageProbeBytes = 64 * 1024;
static const size_t kSvgWrapperMaxBytes = 512 * 1024;
static const size_t kMobiInlineFileMaxBytes = 64 * 1024 * 1024;
static const size_t kMobiInlineRecordMaxBytes = 8 * 1024 * 1024;

static std::string NormalizeZipEntryKey(const std::string &path) {
  std::string normalized;
  normalized.reserve(path.size());
  for (size_t i = 0; i < path.size(); i++) {
    char c = path[i];
    if (c == '\\')
      c = '/';
    if (c >= 'A' && c <= 'Z')
      c = (char)(c - 'A' + 'a');
    normalized.push_back(c);
  }
  return normalized;
}

static bool LocateBookInlineZipEntry(
    unzFile uf, bool *index_built,
    std::unordered_map<std::string, unsigned long> *offsets,
    const std::string &path) {
  if (!uf || !index_built || !offsets || path.empty())
    return false;

  if (!*index_built) {
#ifdef DSLIBRIS_DEBUG
    epub_parse_perf::ScopedTime perf_zip_index_ms(&epub_parse_perf::Snapshot::zip_index_ms);
#endif
    *index_built = true;
    int rc = unzGoToFirstFile(uf);
    while (rc == UNZ_OK) {
      char fname[1024];
      unz_file_info fi;
      if (unzGetCurrentFileInfo(uf, &fi, fname, sizeof(fname), NULL, 0, NULL,
                                0) == UNZ_OK) {
        std::string key = NormalizeZipEntryKey(fname);
        if (!key.empty() && offsets->find(key) == offsets->end()) {
          (*offsets)[key] = (unsigned long)unzGetOffset(uf);
        }
      }
      rc = unzGoToNextFile(uf);
    }
  }

  std::string key = NormalizeZipEntryKey(path);
  std::unordered_map<std::string, unsigned long>::const_iterator hit =
      offsets->find(key);
  if (hit != offsets->end() && unzSetOffset(uf, (uLong)hit->second) == UNZ_OK) {
    return true;
  }

  return unzLocateFile(uf, path.c_str(), 2) == UNZ_OK;
}

static bool ReadZipEntryBinaryPrefix(
    unzFile uf, bool *index_built,
    std::unordered_map<std::string, unsigned long> *offsets,
    const std::string &path, image_memory::Bytes *out, size_t max_prefix_bytes) {
  if (!out || !uf || path.empty() || max_prefix_bytes == 0)
    return false;
  out->clear();

  if (!LocateBookInlineZipEntry(uf, index_built, offsets, path))
    return false;
  if (unzOpenCurrentFile(uf) != UNZ_OK)
    return false;

  unz_file_info fi;
  if (unzGetCurrentFileInfo(uf, &fi, NULL, 0, NULL, 0, NULL, 0) != UNZ_OK ||
      fi.uncompressed_size == 0 ||
      fi.uncompressed_size > kEpubInlineImageMaxBytes) {
    unzCloseCurrentFile(uf);
    return false;
  }

  struct ZipReadCtx { unzFile uf; } read_ctx = {uf};
  const bool ok = image_probe_utils::ReadUntilImageInfo(
      [](void *ctx, unsigned char *dst, unsigned int n) -> int {
        return unzReadCurrentFile(((ZipReadCtx *)ctx)->uf, dst, n);
      },
      &read_ctx, (size_t)fi.uncompressed_size, max_prefix_bytes, out);
  unzCloseCurrentFile(uf);
  return ok;
}

static bool LooksLikeSvgWrapper(const std::string &path_hint,
                                const image_memory::Bytes &buf) {
  return epub_image_utils::LooksLikeSvgWrapper(path_hint, buf);
}

static bool ResolveSvgWrapperImage(unzFile uf, const std::string &svg_path,
                                   const image_memory::Bytes &svg_buf,
                                   image_memory::Bytes *out,
                                   std::string *resolved_path = NULL,
                                   IStatusReporter *reporter = NULL) {
  if (!out || !uf || svg_buf.empty() || svg_buf.size() > kSvgWrapperMaxBytes) {
    if (reporter)
      DBG_LOG(reporter, "EPUB: inline SVG wrapper skip (size/empty)");
    return false;
  }
  bool ok = epub_image_utils::ResolveSvgWrapperImage(
      uf, svg_path, svg_buf, out, kEpubInlineImageMaxBytes, resolved_path);
  if (!ok && reporter) {
    char msg[192];
    snprintf(msg, sizeof(msg), "EPUB: inline SVG wrapper unresolved path=%s",
             svg_path.c_str());
    DBG_LOG(reporter, msg);
  }
  return ok;
}

static bool ReadFileSlice(const std::string &path, u32 start, u32 end,
                          image_memory::Bytes *out) {
  if (!out || path.empty() || end <= start)
    return false;
  out->clear();
  size_t len = (size_t)(end - start);
  if (len == 0 || len > kMobiInlineRecordMaxBytes)
    return false;

  FILE *fp = fopen(path.c_str(), "rb");
  if (!fp)
    return false;
  bool ok = false;
  if (fseek(fp, (long)start, SEEK_SET) == 0) {
    if(out->resize(len))
      ok = fread(out->mutable_data(), 1, len, fp) == len;
  }
  fclose(fp);
  if (!ok)
    out->clear();
  return ok;
}
} // namespace

u16 Book::RegisterInlineImage(const std::string &path) {
  if (path.empty())
    return 0;
  std::unordered_map<std::string, u16>::const_iterator it =
      inline_image_path_index.find(path);
  if (it != inline_image_path_index.end())
    return it->second;
  if (inline_images.size() >= 65535)
    return 0;
  InlineImageEntry entry;
  entry.path = path;
  inline_images.push_back(entry);
  u16 id = (u16)(inline_images.size() - 1);
  inline_image_path_index[path] = id;
  return id;
}

const std::string *Book::GetInlineImagePath(u16 id) const {
  if (id >= inline_images.size())
    return NULL;
  return &inline_images[id].path;
}

u32 Book::GetInlineImageCount() const {
  return (u32)inline_images.size();
}

void Book::SetInlineImageFollowTextLines(u16 id, u8 lines) {
  if (id >= inline_images.size())
    return;
  inline_images[id].follow_text_lines = lines;
}

u8 Book::GetInlineImageFollowTextLines(u16 id) const {
  if (id >= inline_images.size())
    return 0;
  return inline_images[id].follow_text_lines;
}

void Book::ClearInlineImageCache() {
  inline_image_cache.clear();
  inline_image_cache_bytes = 0;
}

void Book::ClearInlineImages() {
  if (inline_image_read_uf_) {
    unzClose((unzFile)inline_image_read_uf_);
    inline_image_read_uf_ = NULL;
  }
  inline_images.clear();
  inline_image_path_index.clear();
  inline_image_probe_uf = NULL;
  inline_image_zip_index_built = false;
  inline_image_zip_offsets.clear();
  inline_image_batch_dims_.clear();
  inline_image_batch_done_ = false;
  mobi_inline_index_ready = false;
  mobi_first_image_index = 0;
  mobi_record_offsets.clear();
  fb2_inline_images.clear();
  fb2_inline_images_bytes = 0;
  ClearInlineImageCache();
}

void *Book::GetInlineImageReadZip() {
  if (inline_image_probe_uf)
    return inline_image_probe_uf;
  if (!inline_image_read_uf_) {
#ifdef DSLIBRIS_DEBUG
    epub_parse_perf::ScopedTime perf_zip_open_ms(&epub_parse_perf::Snapshot::zip_open_ms);
#endif
    const std::string path = foldername + "/" + filename;
    inline_image_read_uf_ = zip_buffered_open::Open(path.c_str());
  }
  return inline_image_read_uf_;
}

void Book::SetInlineImageProbeZip(void *uf) {
  inline_image_probe_uf = uf;
}

bool Book::StoreFb2InlineImage(const std::string &id,
                               const std::string &base64_data) {
  if (id.empty() || base64_data.empty())
    return false;

  std::string key = id;
  if (!key.empty() && key[0] == '#')
    key.erase(0, 1);
  if (key.empty())
    return false;

  size_t old_size = 0;
  std::unordered_map<std::string, image_memory::Bytes>::iterator it =
      fb2_inline_images.find(key);
  if (it != fb2_inline_images.end())
    old_size = it->second.size();

  const size_t retained_size = fb2_inline_images_bytes - old_size;
  const size_t available = std::min(kFb2InlineImageMaxBytes,
      kFb2InlineImageMaxTotalBytes - retained_size);
  image_memory::Bytes decoded;
  if (!DecodeBase64Bytes(base64_data, &decoded, available))
    return false;

  fb2_inline_images_bytes = retained_size + decoded.size();
  fb2_inline_images[key] = std::move(decoded);
  return true;
}

bool Book::LoadInlineImageSource(u16 image_id, image_memory::Bytes *out,
                                 std::string *resolved_path) {
  if (!out)
    return false;
  out->clear();
  if (resolved_path)
    resolved_path->clear();
  if (image_id >= inline_images.size())
    return false;

  IStatusReporter *reporter = GetStatusReporter();
  const std::string &image_path = inline_images[image_id].path;
  if (image_path.empty())
    return false;

  if (image_path.compare(0, 4, "fb2:") == 0) {
    std::string key = image_path.substr(4);
    if (!key.empty() && key[0] == '#')
      key.erase(0, 1);
    std::unordered_map<std::string, image_memory::Bytes>::const_iterator hit =
        fb2_inline_images.find(key);
    if (hit == fb2_inline_images.end() || hit->second.empty()) {
      if (!reflow_cache_reader_ || reflow_cache_reader_->ReadResource(key, out) != reflow_block_cache::Ready)
        return false;
    } else out->Borrow(hit->second.data(),hit->second.size());
    if (resolved_path)
      *resolved_path = image_path;
    return true;
  }

  u16 mobi_recindex = 0;
  if (mobi_parse_inline_image_path(image_path, &mobi_recindex)) {
    if (!mobi_inline_index_ready) {
      mobi_inline_index_ready = true;
      mobi_first_image_index = 0;
      mobi_record_offsets.clear();

      const std::string mobipath=foldername+"/"+filename;
      FILE *fp=fopen(mobipath.c_str(),"rb");
      if(!fp) {mobi_inline_index_ready=false;return false;}
      // Read the Palm table and bounded record prefixes, never the whole book.
      unsigned char header[78];
      bool ok=fseek(fp,0,SEEK_END)==0;
      const long file_size=ok ? ftell(fp) : -1;
      ok=file_size>=78 && (size_t)file_size<=kMobiInlineFileMaxBytes &&
          fseek(fp,0,SEEK_SET)==0 && fread(header,1,sizeof(header),fp)==sizeof(header);
      const unsigned records=ok ? mobi_record_scan::ReadBE16(header+76) : 0;
      const size_t table_end=78+(size_t)records*8;
      ok=ok && records>=2 && table_end<=(size_t)file_size &&
          mobi_record_offsets.resize(records+1);
      for(unsigned i=0;ok && i<records;++i) {
        unsigned char entry[8];
        ok=fread(entry,1,sizeof(entry),fp)==sizeof(entry);
        if(!ok) break;
        const u32 offset=mobi_record_scan::ReadBE32(entry);
        ok=offset>=table_end && offset<(u32)file_size &&
            (!i || offset>=mobi_record_offsets[i-1]);
        mobi_record_offsets.mutable_data()[i]=offset;
      }
      unsigned char rec0[16+0x84]={};
      if(ok) {
        mobi_record_offsets.mutable_data()[records]=(u32)file_size;
        const size_t length=std::min(sizeof(rec0),(size_t)(mobi_record_offsets[1]-mobi_record_offsets[0]));
        ok=length>=16 && fseek(fp,mobi_record_offsets[0],SEEK_SET)==0 &&
            fread(rec0,1,length,fp)==length;
        if(ok) {
          u32 text_count=mobi_record_scan::ReadBE16(rec0+8);
          // Header fields are rec0-relative (see ParseMobiHeaderIndices).
          u32 first_non_book=0xFFFFFFFFu,header_first_image=0xFFFFFFFFu;
          mobi_cover_utils::ParseMobiHeaderIndices(rec0,length,&first_non_book,
              &header_first_image,NULL);
          if(first_non_book==0xFFFFFFFFu) first_non_book=0;
          const bool header_no_images=header_first_image==0xFFFFFFFFu &&
              length>=0x70 && memcmp(rec0+16,"MOBI",4)==0 &&
              (size_t)mobi_record_scan::ReadBE32(rec0+20)+16>=0x70;
          const bool header_image_valid=header_first_image>0 && header_first_image<records;
          if(header_image_valid) mobi_first_image_index=header_first_image;
          const u32 max_text=records>1 ? records-2 : 0;
          if(!text_count || text_count>max_text) text_count=max_text;
          if(first_non_book>1 && first_non_book-1<text_count) text_count=first_non_book-1;
          const u32 probe_start=text_count+1;
          image_memory::Bytes prefix;
          // A valid header index is authoritative; 0xFFFFFFFF means the book has
          // no image records. Only an unknown/zero value falls back to probing.
          const u32 probe_end=(header_image_valid || header_no_images) ? probe_start :
              probe_start+mobi_record_scan::FirstImageProbeLimit(
              records>probe_start ? records-probe_start : 0);
          for(u32 record=probe_start;record<probe_end;++record) {
            const u32 begin=mobi_record_offsets[record],end=mobi_record_offsets[record+1];
            const size_t length=(size_t)(end-begin);
            if(length<32 || length>kMobiInlineRecordMaxBytes) continue;
            const size_t want=std::min(length,(size_t)16384);
            if(!prefix.resize(want) || fseek(fp,begin,SEEK_SET)!=0 ||
                fread(prefix.mutable_data(),1,want,fp)!=want) {ok=false;break;}
            if(mobi_find_image_start_offset(prefix.data(),want)!=SIZE_MAX) {
              mobi_first_image_index=record;break;
            }
          }
          if(!mobi_first_image_index && !header_no_images && probe_start<records) mobi_first_image_index=probe_start;
          if(mobi_first_image_index>=records) mobi_first_image_index=0;
        }
      }
      fclose(fp);
      if(!ok) {
        mobi_record_offsets.clear();mobi_first_image_index=0;
        mobi_inline_index_ready=false;return false;
      }
    }

    if (mobi_first_image_index == 0 || mobi_record_offsets.size() < 3)
      return false;

    u32 record_index = mobi_first_image_index + (u32)(mobi_recindex - 1);
    if (record_index + 1 >= mobi_record_offsets.size())
      return false;

    std::string mobipath = foldername + "/" + filename;
    if (!ReadFileSlice(mobipath, mobi_record_offsets[(size_t)record_index],
                       mobi_record_offsets[(size_t)record_index + 1], out)) {
      return false;
    }

    size_t image_off = mobi_find_image_start_offset(out->data(), out->size());
    if (image_off == SIZE_MAX)
      return false;
    if (image_off > 0)
      out->RemovePrefix(image_off);
    if (out->empty())
      return false;
    if (resolved_path)
      *resolved_path = image_path;
    return true;
  }

#ifdef DSLIBRIS_DEBUG
  const u64 image_read_started = osGetTime();
#endif
  unzFile uf = (unzFile)GetInlineImageReadZip();
  if (!uf)
    return false;

  if (!LocateBookInlineZipEntry(uf, &inline_image_zip_index_built,
                                &inline_image_zip_offsets, image_path)) {
    return false;
  }
  if (unzOpenCurrentFile(uf) != UNZ_OK) {
    return false;
  }

  unz_file_info fi;
  if (unzGetCurrentFileInfo(uf, &fi, NULL, 0, NULL, 0, NULL, 0) != UNZ_OK ||
      fi.uncompressed_size == 0 ||
      fi.uncompressed_size > kEpubInlineImageMaxBytes) {
    unzCloseCurrentFile(uf);
    return false;
  }

  if(!out->resize(fi.uncompressed_size)) {
    unzCloseCurrentFile(uf);return false;
  }
  size_t total=0;
  bool ok=true;
  while(total<out->size()) {
    int n=unzReadCurrentFile(uf,out->mutable_data()+total,(unsigned)(out->size()-total));
    if(n<=0) {ok=false;break;}total+=(size_t)n;
  }
  if(unzCloseCurrentFile(uf)!=UNZ_OK) ok=false;
  if(!ok) {
    out->clear();return false;
  }
#ifdef DSLIBRIS_DEBUG
  DBG_LOGF(GetStatusReporter(), "IMAGE read bytes=%u ms=%llu",
           (unsigned)total,
           (unsigned long long)(osGetTime() - image_read_started));
#endif

  if (resolved_path)
    *resolved_path = image_path;

  const bool is_svg_wrapper = LooksLikeSvgWrapper(image_path, *out);
  if (is_svg_wrapper) {
    // An extension or a textual marker may misidentify a raster. Probe only
    // that ambiguous case; ordinary raster bytes are validated by the decoder.
    int info_w = 0, info_h = 0, info_c = 0;
    if (stbi_info_from_memory(out->data(), (int)out->size(), &info_w, &info_h,
                              &info_c) != 0) {
      return true;
    }
  }

  image_memory::Bytes resolved_svg_image;
  std::string resolved_svg_path;
  if (is_svg_wrapper && reporter) {
    char msg[192];
    snprintf(msg, sizeof(msg), "EPUB: inline SVG wrapper detected id=%u %s",
             (unsigned)image_id, image_path.c_str());
    DBG_LOG(reporter, msg);
  }
  if (is_svg_wrapper &&
      ResolveSvgWrapperImage(uf, image_path, *out, &resolved_svg_image,
                             &resolved_svg_path, reporter)) {
    out->swap(resolved_svg_image);
    if (resolved_path && !resolved_svg_path.empty())
      *resolved_path = resolved_svg_path;
    if (reporter) {
      char msg[192];
      snprintf(msg, sizeof(msg),
               "EPUB: inline SVG wrapper resolved id=%u src=%s bytes=%u",
               (unsigned)image_id,
               resolved_svg_path.empty() ? "(unknown)"
                                         : resolved_svg_path.c_str(),
               (unsigned)out->size());
      DBG_LOG(reporter, msg);
    }
    return true;
  }

  if (is_svg_wrapper) {
    if (reporter) {
      char msg[192];
      snprintf(msg, sizeof(msg), "EPUB: inline SVG wrapper unresolved id=%u %s",
               (unsigned)image_id, image_path.c_str());
      DBG_LOG(reporter, msg);
    }
    out->clear();
    return false;
  }
  return true;
}

void Book::RunInlineImageBatchProbe() {
  inline_image_batch_done_ = true;
  inline_image_batch_dims_.clear();
  // Below this many images the per-entry path costs less than a full pass.
  static const unsigned kMinBatchEntries = 8;
  static const size_t kBatchWindowBytes = 256 * 1024;
#ifdef DSLIBRIS_DEBUG
  const u64 begin_ms = osGetTime();
#endif
  zip_image_batch::Stats stats = {0, 0, 0, 0};
  const std::string zip_path = foldername + "/" + filename;
  if (!zip_image_batch::ProbeArchiveFile(zip_path.c_str(), kBatchWindowBytes,
                                         kMinBatchEntries,
                                         &inline_image_batch_dims_, &stats))
    inline_image_batch_dims_.clear();
#ifdef DSLIBRIS_DEBUG
  if (stats.entries >= kMinBatchEntries) {
    if (IStatusReporter *reporter = GetStatusReporter()) {
      char msg[160];
      snprintf(msg, sizeof(msg),
               "EPUB image batch probe entries=%u sized=%u bytes_read=%u "
               "ms=%llu",
               stats.entries, stats.sized, stats.bytes_read,
               (unsigned long long)(osGetTime() - begin_ms));
      DBG_LOG(reporter, msg);
    }
  }
#endif
}

bool Book::EnsureInlineImageMetadata(u16 image_id, InlineImageMetadata *out) {
  if (out) {
    out->width = 0;
    out->height = 0;
    out->ok = false;
  }
  if (image_id >= inline_images.size())
    return false;

  InlineImageEntry &entry = inline_images[image_id];
  if (!entry.metadata_probed) {
#ifdef DSLIBRIS_DEBUG
    epub_parse_perf::ScopedTime perf_image_probe_ms(&epub_parse_perf::Snapshot::image_probe_ms);
#endif
    entry.metadata_ok = false;
    entry.source_width = 0;
    entry.source_height = 0;

    // Dimensions are a function of the archive alone: a relayout of the same
    // file replays them instead of reading each image prefix again.
    epub_relayout_memo::ImageMap *const probe_memo =
        epub_relayout_memo::ActiveImages();
    const std::string original_path = entry.path;
    const bool memo_eligible =
        probe_memo && original_path.compare(0, 4, "fb2:") != 0 &&
        original_path.compare(0, 14, "mobi:recindex:") != 0;
    if (memo_eligible) {
      const epub_relayout_memo::ImageMap::const_iterator hit =
          probe_memo->find(original_path);
      if (hit != probe_memo->end()) {
        entry.metadata_probed = true;
        entry.metadata_ok = true;
        entry.source_width = hit->second.width;
        entry.source_height = hit->second.height;
        if (!hit->second.resolved_path.empty())
          entry.path = hit->second.resolved_path;
        if (out) {
          out->width = entry.source_width;
          out->height = entry.source_height;
          out->ok = true;
        }
        return true;
      }
    }

    const std::string &image_path = entry.path;
    image_memory::Bytes compressed;
    std::string resolved_path;
    bool need_full_load = false;
    bool already_loaded_full = false;

    if (image_path.compare(0, 4, "fb2:") == 0 ||
        image_path.compare(0, 14, "mobi:recindex:") == 0) {
      // For embedded formats, mark probed immediately (no zip to open).
      entry.metadata_probed = true;
      if (LoadInlineImageSource(image_id, &compressed, &resolved_path) &&
          !compressed.empty()) {
        already_loaded_full = true;
      }
    } else {
      unzFile uf = (unzFile)GetInlineImageReadZip();
      if (!uf) {
        // Zip open failed (likely transient memory pressure).
        // Leave metadata_probed=false so we retry next frame.
        return false;
      }
      // One sequential pass sizes every raster image; later calls are lookups.
      if (!inline_image_batch_done_)
        RunInlineImageBatchProbe();
      const zip_image_batch::DimMap::const_iterator batch_hit =
          inline_image_batch_dims_.find(
              zip_image_batch::NormalizeKey(image_path));
      if (batch_hit != inline_image_batch_dims_.end()) {
        entry.metadata_probed = true;
        entry.metadata_ok = true;
        entry.source_width = batch_hit->second.width;
        entry.source_height = batch_hit->second.height;
        if (memo_eligible) {
          epub_relayout_memo::ImageProbe &stored = (*probe_memo)[original_path];
          stored.width = entry.source_width;
          stored.height = entry.source_height;
          stored.resolved_path.clear();
        }
        if (out) {
          out->width = entry.source_width;
          out->height = entry.source_height;
          out->ok = true;
        }
        return true;
      }
      // Mark probed only after zip was successfully opened.
      entry.metadata_probed = true;
      if (ReadZipEntryBinaryPrefix(uf, &inline_image_zip_index_built,
                                   &inline_image_zip_offsets, image_path,
                                   &compressed, kEpubInlineImageProbeBytes)) {
        need_full_load = LooksLikeSvgWrapper(image_path, compressed);
        if (!need_full_load) {
          resolved_path = image_path;
        }
      }
    }

    if (!already_loaded_full && need_full_load &&
        (!LoadInlineImageSource(image_id, &compressed, &resolved_path) ||
         compressed.empty())) {
      compressed.clear();
    }

    if (!compressed.empty()) {
      int info_w = 0, info_h = 0, info_c = 0;
      bool have_info =
          stbi_info_from_memory(compressed.data(), (int)compressed.size(),
                                &info_w, &info_h, &info_c) != 0;

      // Some EPUB images keep SOF markers beyond the small ZIP prefix probe.
      // If lightweight info probing fails, retry once with the full source so
      // layout gets real dimensions instead of falling back to PAGE mode.
      if ((!have_info || info_w <= 0 || info_h <= 0) && !already_loaded_full &&
          image_path.compare(0, 14, "mobi:recindex:") != 0) {
        image_memory::Bytes full_source;
        std::string full_resolved_path;
        if (LoadInlineImageSource(image_id, &full_source, &full_resolved_path) &&
            !full_source.empty()) {
          compressed.swap(full_source);
          have_info = stbi_info_from_memory(compressed.data(),
                                            (int)compressed.size(), &info_w,
                                            &info_h, &info_c) != 0;
          if (!full_resolved_path.empty() &&
              full_resolved_path.compare(0, 5, "data:") != 0) {
            resolved_path = full_resolved_path;
          }
        }
      }

      if ((!have_info || info_w <= 0 || info_h <= 0) &&
          image_path.compare(0, 14, "mobi:recindex:") == 0) {
        // Some MOBI photo records decode fine but fail the lightweight probe.
        // Fall back to a full decode once so pagination still gets dimensions.
        raster_image::Bitmap decoded;
        const char *error=NULL;
        if(raster_image::Decode(compressed.data(),compressed.size(),1,1,0,
                                &decoded,&error)) {
          info_w=decoded.original_width;info_h=decoded.original_height;
          have_info=true;
        }
      }
      if (have_info && info_w > 0 && info_h > 0) {
        entry.metadata_ok = true;
        entry.source_width = info_w;
        entry.source_height = info_h;
        if (!resolved_path.empty() &&
            resolved_path.compare(0, 5, "data:") != 0) {
          entry.path = resolved_path;
        }
        if (memo_eligible) {
          epub_relayout_memo::ImageProbe &stored = (*probe_memo)[original_path];
          stored.width = info_w;
          stored.height = info_h;
          stored.resolved_path = entry.path == original_path ? std::string()
                                                             : entry.path;
        }
      }
    }
  }

  if (out) {
    out->width = entry.source_width;
    out->height = entry.source_height;
    out->ok = entry.metadata_ok;
  }
  return entry.metadata_ok;
}

bool Book::GetInlineImageMetadata(u16 id, InlineImageMetadata *out) {
  return EnsureInlineImageMetadata(id, out);
}

bool Book::PlanInlineImageLayout(Text *ts, u16 image_id, int current_screen,
                                 int pen_x, int pen_y, bool line_began,
                                 InlineImageContext image_context,
                                 InlineImageLayoutPlan *out,
                                 int author_max_width_override,
                                 bool screen_shows_content) {
  if (!ts || !out)
    return false;

  InlineImageMetadata meta{};
  EnsureInlineImageMetadata(image_id, &meta);

  InlineImageLayoutRequest req{};
  const InlineImageScreenLayout screen_layout =
      ResolveInlineImageScreenLayoutForOrientation(
          (unsigned char)GetOrientation(), current_screen, ts->margin.bottom,
          ts->GetHeight());
  req.screen_width = screen_layout.current_screen_width;
  req.screen_height = screen_layout.current_screen_height;
  req.next_screen_height = screen_layout.next_screen_height;
  req.next_screen_width = screen_layout.next_screen_width;
  req.margin_left = ts->margin.left;
  req.margin_right = ts->margin.right;
  req.margin_top = ts->margin.top;
  req.margin_bottom = screen_layout.current_margin_bottom;
  req.next_margin_bottom = screen_layout.next_margin_bottom;
  req.line_height = ts->GetHeight();
  req.linespacing = ts->linespacing;
  req.pen_x = pen_x;
  req.pen_y = pen_y;
  req.line_began = line_began;
  req.screen_shows_content = screen_shows_content;
  req.image_context = image_context;
  req.current_screen = current_screen;
  req.follow_text_lines = GetInlineImageFollowTextLines(image_id);
  req.author_max_width_px = std::max(0, author_max_width_override);

  *out = ::PlanInlineImageLayout(req, meta);
  return true;
}

bool Book::DrawInlineImage(Text *ts, u16 image_id,
                           const InlineImageLayoutPlan *plan_ptr,
                           int current_screen, u8 align_mode,
                           InlineImageDrawBounds *draw_bounds) {
  if (draw_bounds) *draw_bounds = InlineImageDrawBounds{};
  if (!ts)
    return false;

  InlineImageLayoutPlan local_plan{};
  if (current_screen < 0) {
    const bool left_screen = (ts->GetScreen() == ts->screentop);
    current_screen = ResolveReadingScreenIndexForPhysicalScreen(
        orientation_utils::IsTurnedRight(GetOrientation()), left_screen);
  }
  if (!plan_ptr) {
    if (!PlanInlineImageLayout(ts, image_id, current_screen, ts->GetPenX(),
                               ts->GetPenY(), ts->linebegan,
                               INLINE_IMAGE_CONTEXT_DEFAULT, &local_plan))
      return false;
    plan_ptr = &local_plan;
  }
  const InlineImageLayoutPlan &plan = *plan_ptr;

  const InlineImageScreenLayout draw_screen_layout =
      ResolveInlineImageScreenLayoutForOrientation(
          (unsigned char)GetOrientation(), current_screen, ts->margin.bottom,
          ts->GetHeight());
  const int screen_w = draw_screen_layout.current_screen_width;
  const int screen_h = draw_screen_layout.current_screen_height;
  const int text_w = screen_w - ts->margin.left - ts->margin.right;
  const int line_height = ts->GetHeight();
  const int line_top = ts->GetPenY() - line_height;
  u16 bg565 = ts->GetBgColor();

  int draw_w = plan.draw_width;
  int draw_h = plan.draw_height;
  int start_x = 0;
  int start_y = 0;

  // PAGE mode needs source dimensions to compute draw size before cache
  // lookup. Use metadata (cheap) first; actual pixel decode only on miss.
  int page_imgW = 0, page_imgH = 0;
  bool need_page_recompute =
      (plan.mode == INLINE_IMAGE_LAYOUT_PAGE || draw_w <= 0 || draw_h <= 0);

  if (need_page_recompute) {
    InlineImageMetadata meta{};
    EnsureInlineImageMetadata(image_id, &meta);
    page_imgW = meta.width;
    page_imgH = meta.height;
    if (page_imgW <= 0 || page_imgH <= 0) {
      // Metadata unavailable; falls back after decode below.
      page_imgW = 0;
      page_imgH = 0;
    } else {
      const InlineImagePagePlacement placement =
          ResolveInlineImagePagePlacement(
              screen_w, screen_h, 0, 0, 0,
              draw_screen_layout.current_margin_bottom, page_imgW, page_imgH, 0,
              0, 0);
      draw_w = placement.draw_width;
      draw_h = placement.draw_height;
      start_x = placement.start_x;
      start_y = placement.start_y;
    }
  }

  if (!need_page_recompute) {
    if (plan.mode == INLINE_IMAGE_LAYOUT_INLINE) {
      start_x = ts->GetPenX();
      start_y = line_top;
    } else {
      if (align_mode == 1) {
        start_x = ts->margin.left;
      } else if (align_mode == 2) {
        start_x = screen_w - ts->margin.right - draw_w;
      } else {
        start_x = ts->margin.left + (text_w - draw_w) / 2;
      }
      start_y = line_top;
    }
  }

  auto blit_pixels = [&](const InlineImageCacheEntry &entry, int dst_x,
                         int dst_y) {
    if (draw_bounds) {
      draw_bounds->x0 = std::max(0, dst_x);
      draw_bounds->y0 = std::max(0, dst_y);
      draw_bounds->x1 = std::min(screen_w, dst_x + entry.width);
      draw_bounds->y1 = std::min(screen_h, dst_y + entry.height);
    }
    u16 *dst = ts->GetScreen();
    const int stride = ts->BufferStride();
    const int src_x = std::max(0, -dst_x);
    const int src_end = std::min((int)entry.width, screen_w - dst_x);
    const int first_y = std::max(0, -dst_y);
    const int end_y = std::min((int)entry.height, screen_h - dst_y);
    const int draw_w_local = src_end - src_x;
    if (draw_w_local <= 0)
      return;
    for (int y = first_y; y < end_y; ++y) {
      u16 *dst_row = dst + ((dst_y + y) * stride) + dst_x + src_x;
      if (!entry.opaque_pixels.empty()) {
        const u16 *src_row = entry.opaque_pixels.data() + y * entry.width + src_x;
        memcpy(dst_row, src_row, draw_w_local * sizeof(u16));
        continue;
      }
      const u32 *src_row = entry.pixels.data() + (y * entry.width) + src_x;
      for (int px = 0; px < draw_w_local; px++) {
        u32 argb = src_row[px];
        u8 a = (argb >> 24) & 0xFF;
        u8 r8 = (argb >> 16) & 0xFF;
        u8 g8 = (argb >>  8) & 0xFF;
        u8 b8 =  argb        & 0xFF;
        if (a == 255) {
          dst_row[px] = ((u16)(r8 >> 3) << 11) | ((u16)(g8 >> 2) << 5) | (u16)(b8 >> 3);
        } else if (a > 0) {
          u16 bg = dst_row[px];
          u8 bg_r = ((bg >> 11) & 0x1F) << 3;
          u8 bg_g = ((bg >>  5) & 0x3F) << 2;
          u8 bg_b =  (bg        & 0x1F) << 3;
          u32 ia = 255 - a;
          u8 out_r = (u8)((r8 * a + bg_r * ia + 127) / 255);
          u8 out_g = (u8)((g8 * a + bg_g * ia + 127) / 255);
          u8 out_b = (u8)((b8 * a + bg_b * ia + 127) / 255);
          dst_row[px] = ((u16)(out_r >> 3) << 11) | ((u16)(out_g >> 2) << 5) | (u16)(out_b >> 3);
        }
        // a == 0: fully transparent, skip (leave screen pixel unchanged)
      }
    }
  };

  // At most 64 retained images: compare the complete dimensions without a
  // lossy secondary key that can hide another still-resident variant.
  if (draw_w > 0 && draw_h > 0) {
    for (auto it = inline_image_cache.begin(); it != inline_image_cache.end(); ++it) {
      if (it->image_id == image_id && it->screen_h == (u16)screen_h &&
          it->layout_mode == (u8)plan.mode &&
          it->width == draw_w && it->height == draw_h) {
        inline_image_cache.splice(inline_image_cache.begin(), inline_image_cache, it);
        blit_pixels(inline_image_cache.front(), start_x, start_y);
        return true;
      }
    }
  }

  image_memory::Bytes compressed;
  if (!LoadInlineImageSource(image_id, &compressed, NULL) || compressed.empty()) {
    if (IStatusReporter *reporter = GetStatusReporter()) {
      char msg[192];
      snprintf(msg, sizeof(msg), "IMAGE: source load failed id=%u %s",
               (unsigned)image_id, image_id < inline_images.size()
                                       ? inline_images[image_id].path.c_str() : "?");
      DBG_LOG(reporter, msg);
    }
    return false;
  }

  raster_image::ArgbBitmap decoded;
  const char *error=NULL;
  const bool exact_size = draw_w > 0 && draw_h > 0 &&
      !(need_page_recompute && page_imgW == 0 && page_imgH == 0);
  if(!raster_image::DecodeArgb(compressed.data(),compressed.size(),
      draw_w>0 ? draw_w : screen_w,draw_h>0 ? draw_h : screen_h,
      &decoded,&error,exact_size)) {
    if (IStatusReporter *reporter = GetStatusReporter()) {
      char msg[224];
      snprintf(msg, sizeof(msg),
               "IMAGE: decode failed id=%u bytes=%u target=%dx%d reason=%s",
               (unsigned)image_id, (unsigned)compressed.size(),
               draw_w > 0 ? draw_w : screen_w, draw_h > 0 ? draw_h : screen_h,
               error ? error : "unknown");
      DBG_LOG(reporter, msg);
    }
    return false;
  }
  if(need_page_recompute && page_imgW==0 && page_imgH==0) {
    const auto placement=ResolveInlineImagePagePlacement(
        screen_w,screen_h,0,0,0,draw_screen_layout.current_margin_bottom,
        decoded.original_width,decoded.original_height,0,0,0);
    draw_w=placement.draw_width;draw_h=placement.draw_height;
    start_x=placement.start_x;start_y=placement.start_y;
  }
  if(draw_w<=0 || draw_h<=0 || (long long)draw_w*draw_h>1500000LL) return false;
  InlineImageCacheEntry entry;
  entry.image_id=image_id;entry.screen_h=(u16)screen_h;entry.bg565=bg565;
  entry.layout_mode=(u8)plan.mode;entry.width=(u16)draw_w;entry.height=(u16)draw_h;
  if(draw_w==decoded.width && draw_h==decoded.height) {
    entry.pixels=std::move(decoded.pixels);
  } else {
    if(!entry.pixels.resize((size_t)draw_w*draw_h,6000000)) return false;
    // Every destination row uses the same nearest-neighbor source columns.
    image_memory::Buffer<size_t> source_x;
    if (!source_x.resize((size_t)draw_w)) return false;
    for (int x = 0; x < draw_w; ++x)
      source_x.mutable_data()[(size_t)x] = (size_t)x * decoded.width / draw_w;
    for(int y=0;y<draw_h;++y) {
      const size_t sy=(size_t)y*decoded.height/draw_h;
      const u32 *src = decoded.pixels.data() + sy * decoded.width;
      u32 *dst = entry.pixels.mutable_data() + (size_t)y * draw_w;
      for(int x=0;x<draw_w;++x)
        dst[x] = src[source_x[(size_t)x]];
    }
  }

  decoded.pixels.clear();

  bool opaque = true;
  for (size_t i = 0; i < entry.pixels.size(); ++i) {
    if ((entry.pixels[i] >> 24) != 255) { opaque = false; break; }
  }
  // Transparent images must blend with the actual framebuffer: composing with
  // a single theme color would erase text/background detail below transparent
  // pixels. Opaque images can retain exactly the existing conversion once.
  if (opaque && entry.opaque_pixels.resize(entry.pixels.size())) {
    u16 *dst = entry.opaque_pixels.mutable_data();
    for (size_t i = 0; i < entry.pixels.size(); ++i) {
      const u32 argb = entry.pixels[i];
      dst[i] = (u16)(((argb >> 19) & 31) << 11) |
               (u16)(((argb >> 10) & 63) << 5) | (u16)((argb >> 3) & 31);
    }
    entry.pixels.clear();
  }
  const size_t entry_bytes = entry.ByteSize();
  if (entry_bytes <= kInlineImageCacheMaxBytes) {
    while (
        !inline_image_cache.empty() &&
        (inline_image_cache_bytes + entry_bytes > kInlineImageCacheMaxBytes ||
         inline_image_cache.size() >= kInlineImageCacheMaxEntries)) {
      inline_image_cache_bytes -=
          inline_image_cache.back().ByteSize();
      inline_image_cache.pop_back();
    }
    inline_image_cache.push_front(std::move(entry));
    inline_image_cache_bytes += entry_bytes;
    blit_pixels(inline_image_cache.front(), start_x, start_y);
  } else {
    blit_pixels(entry, start_x, start_y);
  }

  return true;
}
