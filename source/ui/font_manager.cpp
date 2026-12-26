#include "shared/perf_turn.h"
#include "ui/font_manager.h"
#include "ui/sfnt_advance.h"

#include FT_SIZES_H

#include <dirent.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <sys/stat.h>

#include "shared/bugfix_utils.h"
#include "shared/debug_log.h"
#include "shared/heap_budget.h"
#include "shared/main.h"
#include "ui/font_constants.h"
#include "ui/font_chunk_stream.h"
#include "ui/font_memory_policy.h"
#include "shared/path_constants.h"
#include "ui/screen_constants.h"
#include "ui/text.h"
#include "ui/text_cache_utils.h"
#include "ui/text_limits.h"

#ifdef DSLIBRIS_DEBUG
#define FONT_ADVANCE_COUNT(field) (++advance_perf_.field)
#else
#define FONT_ADVANCE_COUNT(field) ((void)0)
#endif

namespace {

// Rendered bitmaps share one bounded LRU across sizes. Use the face's actual
// size because the browser face stays at 12px and fallbacks follow the requester.
static u32 GlyphCacheKey(u32 ucs, FT_Face face) {
  const u32 height = face && face->size ? face->size->metrics.y_ppem : 0;
  return (height << 24) | (ucs & 0x00FFFFFFu);
}

// Empty outlines are normal for spaces. Only Arabic presentation forms are
// known to contain mapped, advancing glyphs that need a fallback for ink.
static bool IsGhostGlyph(u32 ucs, FT_GlyphSlot glyph) {
  return ucs >= 0xFE70u && ucs <= 0xFEFFu && glyph->advance.x != 0 &&
         glyph->format == FT_GLYPH_FORMAT_OUTLINE &&
         glyph->outline.n_contours == 0;
}

static bool FileReadable(const char *path) {
  if (!path || !*path)
    return false;
  FILE *fp = fopen(path, "rb");
  if (!fp)
    return false;
  fclose(fp);
  return true;
}

static bool IsArchiveAbsolutePath(const std::string &path) {
  return path.find(":/") != std::string::npos ||
         (!path.empty() && path[0] == '/');
}

static std::string ResolveFontPath(const std::string &fontdir,
                                    const std::string &filename) {
  if (filename.empty())
    return filename;
  if (IsArchiveAbsolutePath(filename))
    return filename;

  const std::string configured_dir =
      !fontdir.empty() ? fontdir : paths::GetFontDir();
  const std::string configured = configured_dir + "/" + filename;
  if (FileReadable(configured.c_str()))
    return configured;

  const std::string sdmc = paths::GetFontDir() + "/" + filename;
  if (FileReadable(sdmc.c_str()))
    return sdmc;

  const std::string romfs = std::string("romfs:/3ds/3dslibris/font/") + filename;
  if (FileReadable(romfs.c_str()))
    return romfs;

  return configured;
}

static FT_Error TextFaceRequester(FTC_FaceID face_id, FT_Library library,
                                  FT_Pointer request_data, FT_Face *aface) {
  (void)request_data;
  TextFace face = (TextFace)face_id;
  return FT_New_Face(library, face->file_path, face->face_index, aface);
}

}

FontManager::FontManager(Text *owner)
    : parent(owner), library(nullptr), error(0), ftc(false), charmap_index(0),
      pixelsize(12), fallback_count_(0) {
  faces.fill(NULL);
  face_load_attempted_.fill(false);
  for (int i = 0; i < kMaxFallbackFaces; i++) {
    fallback_faces_[i] = nullptr;
    fallback_streams_[i] = nullptr;
  }
  filenames[TEXT_STYLE_REGULAR] = FONTREGULARFILE;
  filenames[TEXT_STYLE_BOLD] = FONTBOLDFILE;
  filenames[TEXT_STYLE_ITALIC] = FONTITALICFILE;
  filenames[TEXT_STYLE_BOLDITALIC] = FONTBOLDITALICFILE;
  filenames[TEXT_STYLE_BROWSER] = FONTBROWSERFILE;
  filenames[TEXT_STYLE_MONO] = FONTMONOFILE;
  filenames[TEXT_STYLE_MONO_BOLD] = FONTMONOBOLDFILE;
  filenames[TEXT_STYLE_MONO_ITALIC] = FONTMONOITALICFILE;
  filenames[TEXT_STYLE_MONO_BOLDITALIC] = FONTMONOBOLDITALICFILE;

  if (parent) {
    ftc = false;
    pixelsize = parent->pixelsize;
    margin.left = parent->margin.left;
    margin.right = parent->margin.right;
    margin.top = parent->margin.top;
    margin.bottom = parent->margin.bottom;
  } else {
    margin.left = MARGINLEFT;
    margin.right = MARGINRIGHT;
    margin.top = MARGINTOP;
    margin.bottom = MARGINBOTTOM;
  }

  imagetype.face_id = (FTC_FaceID)&face_id;
  imagetype.flags = FT_LOAD_DEFAULT;
  imagetype.height = pixelsize;
  imagetype.width = 0;
}

FontManager::~FontManager() {
  UnloadFallbackFonts();
  ClearCache();
  for (std::map<FT_Face, Cache *>::iterator iter = textCache.begin();
       iter != textCache.end(); iter++) {
    delete iter->second;
  }
  textCache.clear();

  for (FT_Face face : faces) {
    if (face)
      FT_Done_Face(face);
  }
  for (int i = 0; i < (int)face_mem_.size(); ++i)
    ReleasePrimaryFace(i);
  if (library)
    FT_Done_FreeType(library);
}

FT_Face FontManager::GetFace(u8 style) {
  if (style < faces.size() && !faces[style] && library && !ftc &&
      !face_load_attempted_[style])
    CreateConfiguredFace(style);
  FT_Face face = style < faces.size() ? faces[style] : NULL;
  if (!face && style >= TEXT_STYLE_MONO && style <= TEXT_STYLE_MONO_BOLDITALIC)
    return GetFace((u8)(style - TEXT_STYLE_MONO));
  EnsureFacePixelSize(face);
  return face;
}

void FontManager::EnsureFacePixelSize(FT_Face face) {
  if (ftc || !face)
    return;
  // Fallback sizes are selected from the requesting face before CacheGlyph.
  // Preserve that selection when CacheGlyph ensures the resolved face again.
  for (int i = 0; i < fallback_count_; ++i) {
    if (fallback_faces_[i] == face)
      return;
  }
  SetFacePixelSize(face, faces[TEXT_STYLE_BROWSER] == face ? 12 : pixelsize);
}

void FontManager::SetFacePixelSize(FT_Face face, unsigned size) {
  if (!face)
    return;
  if (face->size && face->size->metrics.y_ppem == size)
    return;
  Cache *face_cache = GetFaceCache(face);
  if (!face_cache || !face->size) {
    FT_Set_Pixel_Sizes(face, 0, size);
    return;
  }

  FT_Size previous = face->size;
  if (!face_cache->inactive_size &&
      FT_New_Size(face, &face_cache->inactive_size)) {
    // Keep rendering available under memory pressure using the original path.
    FT_Set_Pixel_Sizes(face, 0, size);
    return;
  }
  FT_Size next = face_cache->inactive_size;
  if (FT_Activate_Size(next))
    return;
  if (next->metrics.y_ppem != size && FT_Set_Pixel_Sizes(face, 0, size)) {
    FT_Activate_Size(previous);
    return;
  }
  // A third requested size reuses the inactive object, keeping two per face.
  face_cache->inactive_size = previous;
}

Cache *FontManager::GetFaceCache(FT_Face face) {
  if (cached_face_ != face) {
    cached_face_ = face;
    cached_face_data_ = text_cache_utils::FindFaceCache(textCache, face);
  }
  return cached_face_data_;
}

FT_Error FontManager::InitFreeTypeCache(void) {
  auto init_error = FT_Init_FreeType(&library);
  if (init_error)
    return init_error;
  init_error = FTC_Manager_New(library, 0, 0, 0, &TextFaceRequester, NULL,
                               &cache.manager);
  if (init_error)
    return init_error;
  init_error = FTC_ImageCache_New(cache.manager, &cache.image);
  if (init_error)
    return init_error;
  init_error = FTC_SBitCache_New(cache.manager, &cache.sbit);
  if (init_error)
    return init_error;
  init_error = FTC_CMapCache_New(cache.manager, &cache.cmap);
  if (init_error)
    return init_error;

  sprintf(face_id.file_path, "%s/%s", fontdir_.c_str(),
          filenames[TEXT_STYLE_REGULAR].c_str());
  face_id.face_index = 0;
  init_error =
      FTC_Manager_LookupFace(cache.manager, (FTC_FaceID)&face_id,
                             &faces[TEXT_STYLE_REGULAR]);
  if (init_error)
    return init_error;

  return 0;
}

// FT_Stream backed by a chunk cache. The record lives as long as the face.
struct FallbackStream {
  FT_StreamRec rec;
  font_chunk::ChunkFile *file;
};

#ifdef __3DS__
static unsigned long ChunkStreamRead(FT_Stream stream, unsigned long offset,
                                     unsigned char *buffer,
                                     unsigned long count) {
  FallbackStream *fs = (FallbackStream *)stream->descriptor.pointer;
  return fs->file->Read(offset, buffer, count);
}

static uint64_t ChunkClock() { return osGetTime(); }
#endif

void FontManager::FreeFallbackStream(FallbackStream *stream) {
  if (!stream)
    return;
  delete stream->file;
  delete stream;
}

FT_Error FontManager::OpenFallbackFace(int index, const std::string &path,
                                       FT_Face *out, FallbackStream **stream) {
  *stream = nullptr;
#ifdef __3DS__
  static int new3ds = -1;
  if (new3ds < 0) {
    bool n = false;
    APT_CheckNew3DS(&n);
    new3ds = n ? 1 : 0;
  }
  FILE *f = fopen(path.c_str(), "rb");
  long len = -1;
  if (f) {
    if (fseek(f, 0, SEEK_END) == 0)
      len = ftell(f);
    fclose(f);
  }
  const size_t cap = len > 0 ? font_memory::FallbackChunkCapacity(
                                   new3ds == 1, (size_t)len,
                                   (uint32_t)heap_budget::FreeBytes())
                             : 0;
  if (cap > 0) {
    FallbackStream *fs = new (std::nothrow) FallbackStream();
    font_chunk::ChunkFile *file =
        fs ? font_chunk::ChunkFile::Open(path.c_str(), cap, ChunkClock)
           : nullptr;
    if (fs && file) {
      memset(&fs->rec, 0, sizeof(fs->rec));
      fs->file = file;
      fs->rec.size = file->Size();
      fs->rec.pos = 0;
      fs->rec.descriptor.pointer = fs;
      fs->rec.read = ChunkStreamRead;
      fs->rec.close = nullptr;
      FT_Open_Args args;
      memset(&args, 0, sizeof(args));
      args.flags = FT_OPEN_STREAM;
      args.stream = &fs->rec;
      FT_Error err = FT_Open_Face(library, &args, 0, out);
      if (!err) {
        *stream = fs;
        DBG_LOGF(parent ? parent->reporter_ : nullptr,
                 "[OK] Fallback font[%d] chunk-cached cap_chunks=%u size=%u: %s",
                 index, (unsigned)file->Capacity(), (unsigned)file->Size(),
                 path.c_str());
        return 0;
      }
    }
    if (fs) {
      fs->file = file;
      FreeFallbackStream(fs);
    }
  }
#else
  (void)index;
#endif
  return FT_New_Face(library, path.c_str(), 0, out);
}

FT_Error FontManager::OpenPrimaryFace(int style, const std::string &path,
                                      FT_Face *out, unsigned char **mem,
                                      size_t *mem_size) {
  *mem = nullptr;
  *mem_size = 0;
#ifdef __3DS__
  {
    FILE *f = fopen(path.c_str(), "rb");
    if (f) {
      long len = -1;
      if (fseek(f, 0, SEEK_END) == 0)
        len = ftell(f);
      size_t resident = 0;
      for (size_t i = 0; i < face_mem_size_.size(); ++i)
        if ((int)i != style)
          resident += face_mem_size_[i];
      if (len > 0 && fseek(f, 0, SEEK_SET) == 0 &&
          font_memory::ShouldLoadIntoMemory(
              (size_t)len, resident,
              (uint32_t)heap_budget::FreeBytes())) {
        unsigned char *buf = (unsigned char *)malloc((size_t)len);
        if (buf && fread(buf, 1, (size_t)len, f) == (size_t)len) {
          if (FT_New_Memory_Face(library, buf, (FT_Long)len, 0, out) == 0) {
            fclose(f);
            *mem = buf;
            *mem_size = (size_t)len;
            DBG_LOGF(parent ? parent->reporter_ : nullptr,
                     "[OK] Font memory-backed style=%d bytes=%u: %s", style,
                     (unsigned)len, path.c_str());
            return 0;
          }
        }
        free(buf);
      }
      fclose(f);
    }
  }
#else
  (void)style;
#endif
  return FT_New_Face(library, path.c_str(), 0, out);
}

void FontManager::ReleasePrimaryFace(int style) {
  free(face_mem_[(size_t)style]);
  face_mem_[(size_t)style] = nullptr;
  face_mem_size_[(size_t)style] = 0;
}

FT_Error FontManager::CreateFace(int style) {
  if (style < 0 || (size_t)style >= faces.size())
    return FT_Err_Invalid_Argument;
  face_load_attempted_[(size_t)style] = true;
  const std::string path = ResolveFontPath(fontdir_, filenames[style]);
  FT_Face loaded_face = nullptr;
  unsigned char *loaded_mem = nullptr;
  size_t loaded_mem_size = 0;
  error = OpenPrimaryFace(style, path, &loaded_face, &loaded_mem,
                          &loaded_mem_size);
  if (error) {
    printf("[FAIL] Font(%d): %s\n", error, path.c_str());
    return error;
  }

  error = FT_Select_Charmap(loaded_face, FT_ENCODING_UNICODE);
  if (error) {
    printf("[FAIL] Charmap(%d): %s\n", error, path.c_str());
    FT_Done_Face(loaded_face);
    free(loaded_mem);
    return error;
  }

  auto size = pixelsize;
  if (style == TEXT_STYLE_BROWSER)
    size = 12;

  error = FT_Set_Pixel_Sizes(loaded_face, 0, size);
  if (error) {
    printf("[FAIL] Pixel size(%d): %s\n", error, path.c_str());
    FT_Done_Face(loaded_face);
    free(loaded_mem);
    return error;
  }

  Cache *new_cache = new (std::nothrow) Cache();
  if (!new_cache) {
    printf("[FAIL] Glyph cache alloc: %s\n", path.c_str());
    FT_Done_Face(loaded_face);
    free(loaded_mem);
    return FT_Err_Out_Of_Memory;
  }

  FT_Face old_face = faces[(size_t)style];

  faces[(size_t)style] = loaded_face;
  ++font_revision_;
  textCache[loaded_face] = new_cache;
  advanceCache.erase(loaded_face);

  if (old_face && old_face != loaded_face) {
    ClearCache(old_face);
    std::map<FT_Face, Cache *>::iterator old_cache_it = textCache.find(old_face);
    if (old_cache_it != textCache.end()) {
      delete old_cache_it->second;
      textCache.erase(old_cache_it);
    }
    FT_Done_Face(old_face);
  }
  // The old face is gone; replace its buffer with the new face's.
  ReleasePrimaryFace(style);
  face_mem_[(size_t)style] = loaded_mem;
  face_mem_size_[(size_t)style] = loaded_mem_size;

  printf("[OK] Font: %s\n", path.c_str());

  return error;
}

FT_Error FontManager::CreateConfiguredFace(int style) {
  FT_Error err = CreateFace(style);
  const char *bundled = paths::kDefaultFonts[style][0];
  if (err && filenames[style] != bundled) {
    // Pre-init settings cannot validate a face yet. Retain the same bundled
    // fallback used when changing an already initialized font fails.
    filenames[style] = bundled;
    err = CreateFace(style);
  }
  return err;
}

int FontManager::InitCache(void) {
  error = FT_Init_FreeType(&library);
  if (error) {
    printf("[FAIL] FreeType init(%d)\n", error);
    return error;
  }

  const int styles[] = {TEXT_STYLE_BROWSER, TEXT_STYLE_REGULAR,
                        TEXT_STYLE_ITALIC, TEXT_STYLE_BOLD,
                        TEXT_STYLE_BOLDITALIC};
  FT_Error first_error = 0;
  for (int i = 0; i < (int)(sizeof(styles) / sizeof(styles[0])); i++) {
    FT_Error err = CreateConfiguredFace(styles[i]);
    if (err && !first_error)
      first_error = err;
  }

  return first_error;
}

int FontManager::Init() {
  if (parent)
    pixelsize = parent->pixelsize;
  int err;
  if (ftc)
    err = InitFreeTypeCache();
  else
    err = InitCache();
  if (err == 0) {
    fallback_count_ = 0;
    for (int i = 0; i < kMaxFallbackFaces; ++i) {
      const std::string path = fallback_filenames_[i];
      fallback_filenames_[i].clear();
      if (!path.empty()) SetFallbackFile(i, path.c_str());
    }
    AutoLoadCjkFallbackFonts();
  }
  return err;
}

void FontManager::ReportFace(FT_Face face) {
  printf("%s\n", face->family_name);
  printf("%s\n", face->style_name);
  printf("faces %ld\n", face->num_faces);
  printf("glyphs %ld\n", face->num_glyphs);
  printf("fixed-sizes %d\n", face->num_fixed_sizes);
  for (int i = 0; i < face->num_fixed_sizes; i++) {
    printf(" w %d h %d\n", face->available_sizes[i].width,
           face->available_sizes[i].height);
  }
}

int FontManager::CacheGlyph(u32 ucs, FT_Face face) {
  PERF_TURN_SCOPE(kGlyphMiss);
  PERF_TURN_COUNT(glyph_miss);
  PERF_TURN_COUNT(ft_loads);
  ++glyph_miss_count_;
  EnsureFacePixelSize(face);
  Cache *face_cache = GetFaceCache(face);
  if (!face || !face_cache)
    return -1;
  const u32 cache_key = GlyphCacheKey(ucs, face);
  uint32_t evicted_key = 0;
  if (face_cache->lru.Insert(cache_key, &evicted_key)) {
    auto evicted =
        face_cache->cacheMap.find(evicted_key);
    if (evicted != face_cache->cacheMap.end()) {
      face_cache->ForgetLatin1(evicted_key);
      delete[] evicted->second->bitmap.buffer;
      delete evicted->second;
      face_cache->cacheMap.erase(evicted);
    }
#ifdef DSLIBRIS_DEBUG
    static unsigned int s_glyph_eviction_logs = 0;
    s_glyph_eviction_logs++;
    (void)s_glyph_eviction_logs;
#endif
  }

  FT_Load_Char(face, ucs, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL);
  FT_GlyphSlot src = face->glyph;
  FT_GlyphSlot dst = new FT_GlyphSlotRec;
  int x = src->bitmap.rows;
  int y = src->bitmap.width;
  dst->bitmap.buffer = new unsigned char[x * y];
  memcpy(dst->bitmap.buffer, src->bitmap.buffer, x * y);
  dst->bitmap.rows = src->bitmap.rows;
  dst->bitmap.width = src->bitmap.width;
  dst->bitmap_top = src->bitmap_top;
  dst->bitmap_left = src->bitmap_left;
  dst->advance = src->advance;
  // Layout measures fallback glyphs from hmtx (GetAdvance); draw the same.
  if (IsFallbackFace(face)) {
    const int px = FallbackAdvancePx(face, src->glyph_index);
    if (px >= 0)
      dst->advance.x = (FT_Pos)px << 6;
  }
  const auto inserted = face_cache->cacheMap.insert(std::make_pair(cache_key, dst));
  face_cache->RememberLatin1(ucs, cache_key, inserted.first->second);
  return ucs;
}

FT_UInt FontManager::GetGlyphIndex(u32 ucs) {
  if (ftc)
    return FTC_CMapCache_Lookup(cache.cmap, (FTC_FaceID)&face_id, -1, ucs);
  FT_Face face = GetFace((u8)parent->GetStyle());
  if (!face)
    return 0;
  return FT_Get_Char_Index(face, ucs);
}

int FontManager::GetGlyphBitmap(u32 ucs, FTC_SBit *asbit, FTC_Node *anode) {
  if (!ftc)
    return 1;
  imagetype.face_id = (FTC_FaceID)&face_id;
  imagetype.height = pixelsize;
  imagetype.flags = FT_LOAD_RENDER;
  return FTC_SBitCache_Lookup(cache.sbit, &imagetype, GetGlyphIndex(ucs), asbit,
                              anode);
}

FT_GlyphSlot FontManager::GetGlyph(u32 ucs, int flags, FT_Face face) {
  if (ftc)
    halt(parent, "error: GetGlyph() called with ftc enabled");

  EnsureFacePixelSize(face);

  // Fast path: if glyph is already cached for the primary face, return it
  // immediately without any FreeType calls. This must happen before the ghost
  // check below, which would otherwise call FT_Load_Char on every glyph even
  // when the result is already in the cache.
  if (face) {
    Cache *primary_cache = GetFaceCache(face);
    if (primary_cache) {
      const u32 key = GlyphCacheKey(ucs, face);
      FT_GlyphSlot glyph = primary_cache->FindGlyph(ucs, key);
      if (glyph) {
        PERF_TURN_COUNT(glyph_hit);
        if (parent->tr)
          parent->tr->SetHit(true);
        primary_cache->lru.Touch(key);
        return glyph;
      }
    }
  }

  // Try fallback if primary face lacks this glyph, or has a "ghost glyph"
  // (cmap entry exists but no ink — common in Unicode fonts for Arabic
  // Presentation Forms U+FE70-U+FEFF).
  // Ghost check is restricted to the Arabic Presentation Forms block where
  // ghost glyphs are actually observed, to avoid FT_Load_Char on every
  // Latin/Cyrillic/etc. codepoint.
  if (face && fallback_count_ > 0) {
    bool needs_fallback = !FT_Get_Char_Index(face, ucs);
    if (!needs_fallback && ucs >= 0xFE70u && ucs <= 0xFEFFu) {
      FT_Error load_err = FT_Load_Char(face, ucs, FT_LOAD_DEFAULT);
      if (!load_err && IsGhostGlyph(ucs, face->glyph)) {
        needs_fallback = true;
      }
    }
    if (needs_fallback) {
      FT_Face fb = FindFallbackFace(ucs);
      if (fb) {
        SetFacePixelSize(fb, face->size->metrics.y_ppem);
        face = fb;
      }
    }
  }

  Cache *face_cache = GetFaceCache(face);
  if (!face || !face_cache) {
    if (parent->tr)
      parent->tr->SetHit(false);
    if (!face)
      return nullptr;
    FT_Load_Char(face, ucs, flags);
    return face->glyph;
  }
  const u32 cache_key = GlyphCacheKey(ucs, face);
  FT_GlyphSlot glyph = face_cache->FindGlyph(ucs, cache_key);
  if (glyph) {
    PERF_TURN_COUNT(glyph_hit);
    if (parent->tr)
      parent->tr->SetHit(true);
    face_cache->lru.Touch(cache_key);
    return glyph;
  }

  if (parent->tr)
    parent->tr->SetHit(false);
  int i = CacheGlyph(ucs, face);
  if (i >= 0)
    return face_cache->cacheMap[cache_key];

  FT_Load_Char(face, ucs, flags);
  return face->glyph;
}

#ifdef DSLIBRIS_DEBUG
void FontManager::LogAdvancePerf() {
  IStatusReporter *reporter = parent ? parent->reporter_ : nullptr;
  if (!reporter || !DBG_SHOULD_LOG(DBG_LEVEL_INFO, DBG_CAT_PERF))
    return;
  DBG_LOGF_CAT(reporter, DBG_LEVEL_INFO, DBG_CAT_PERF,
               "ADVANCE calls=%llu hits=%llu misses=%llu loads=%llu load_ms=%llu",
               (unsigned long long)advance_perf_.calls,
               (unsigned long long)advance_perf_.hits,
               (unsigned long long)advance_perf_.misses,
               (unsigned long long)advance_perf_.loads,
               (unsigned long long)advance_perf_.load_ms);
  DBG_LOGF_CAT(reporter, DBG_LEVEL_INFO, DBG_CAT_PERF,
               "ADVANCE fallback searches=%llu hits=%llu unresolved=%llu ftc=%d",
               (unsigned long long)advance_perf_.fallback_searches,
               (unsigned long long)advance_perf_.fallback_hits,
               (unsigned long long)advance_perf_.unresolved, ftc ? 1 : 0);
  for (int i = 0; i < kMaxFallbackFaces; ++i) {
    if (!fallback_streams_[i])
      continue;
    DBG_LOGF_CAT(reporter, DBG_LEVEL_INFO, DBG_CAT_PERF,
                 "FONTSTREAM face=%d loads=%u bytes=%u read_ms=%u", i,
                 (unsigned)fallback_streams_[i]->file->Loads(),
                 (unsigned)fallback_streams_[i]->file->BytesRead(),
                 (unsigned)fallback_streams_[i]->file->ReadMs());
  }
  for (const auto &face : advanceCache) {
    size_t per_size[256] = {};
    for (const auto &entry : face.second)
      ++per_size[entry.first >> 24];
    DBG_LOGF_CAT(reporter, DBG_LEVEL_INFO, DBG_CAT_PERF,
                 "ADVANCE face=%p entries=%lu value_bytes=%lu bucket_slots=%lu",
                 (void *)face.first, (unsigned long)face.second.size(),
                 (unsigned long)(face.second.size() * sizeof(decltype(face.second)::value_type)),
                 (unsigned long)face.second.bucket_count());
    for (unsigned px = 0; px < 256; ++px) {
      if (per_size[px])
        DBG_LOGF_CAT(reporter, DBG_LEVEL_INFO, DBG_CAT_PERF,
                     "ADVANCE face=%p px=%u entries=%lu", (void *)face.first,
                     px, (unsigned long)per_size[px]);
    }
  }
}
#endif

void FontManager::ClearCache() {
#ifdef DSLIBRIS_DEBUG
  LogAdvancePerf();
#endif
  for (FT_Face face : faces) {
    if (face)
      ClearCache(face);
  }
  advanceCache.clear();
#ifdef DSLIBRIS_DEBUG
  advance_perf_ = AdvancePerf();
#endif
}

void FontManager::ClearCache(u8 style) { ClearCache(GetFace(style)); }

void FontManager::ClearRenderCache(FT_Face face) {
  Cache *face_cache = GetFaceCache(face);
  if (!face_cache)
    return;
  // ClearCache runs before a face's Cache object is deleted or replaced.
  cached_face_ = nullptr;
  cached_face_data_ = nullptr;
  for (auto iter = face_cache->cacheMap.begin();
       iter != face_cache->cacheMap.end(); iter++) {
    delete[] iter->second->bitmap.buffer;
    delete iter->second;
  }
  face_cache->cacheMap.clear();
  face_cache->latin1_slots.fill(nullptr);
  face_cache->lru.Clear();
}

void FontManager::ClearCache(FT_Face face) {
  ClearRenderCache(face);
  advanceCache.erase(face);
}

u8 FontManager::GetAdvance(u32 ucs, FT_Face face) {
  EnsureFacePixelSize(face);
  FONT_ADVANCE_COUNT(calls);
  if (ftc) {
    auto gindex = GetGlyphIndex(ucs);

    FTC_SBit psbit;
    error = FTC_SBitCache_Lookup(cache.sbit, &imagetype, gindex, &psbit, NULL);
    if (!error)
      return psbit->xadvance;

    FT_Glyph glyph;
    error = FTC_ImageCache_Lookup(cache.image, &imagetype, gindex, &glyph, NULL);
    if (!error)
      return (glyph->advance).x;
  } else {
    bool needs_fallback = false;
    bool primary_loaded = false;
    u8 primary_advance = 0;
#ifdef ADVANCE_NO_CACHE
    FONT_ADVANCE_COUNT(misses);
    auto gindex = FT_Get_Char_Index(face, ucs);
    if (!gindex) {
      needs_fallback = true;
    } else {
      FONT_ADVANCE_COUNT(loads);
      PERF_TURN_COUNT(ft_loads);
#ifdef DSLIBRIS_DEBUG
      const u64 advance_load_begin = osGetTime();
#endif
      error = FT_Load_Glyph(face, gindex, FT_LOAD_DEFAULT);
#ifdef DSLIBRIS_DEBUG
      advance_perf_.load_ms += osGetTime() - advance_load_begin;
#endif
      if (!error) {
        primary_loaded = true;
        primary_advance = face->glyph->advance.x >> 6;
        bool ghost = IsGhostGlyph(ucs, face->glyph);
        if (!ghost)
          return face->glyph->advance.x >> 6;
        needs_fallback = true;
      }
    }
#else
    const u32 cache_key = GlyphCacheKey(ucs, face);
    auto &faceAdvanceCache = advanceCache[face];
    auto iter = faceAdvanceCache.find(cache_key);
    if (iter != faceAdvanceCache.end()) {
      FONT_ADVANCE_COUNT(hits);
      return iter->second;
    }
    FONT_ADVANCE_COUNT(misses);

    if (!FT_Get_Char_Index(face, ucs)) {
      needs_fallback = true;
    } else {
      FONT_ADVANCE_COUNT(loads);
      PERF_TURN_COUNT(ft_loads);
#ifdef DSLIBRIS_DEBUG
      const u64 advance_load_begin = osGetTime();
#endif
      error = FT_Load_Char(face, ucs, FT_LOAD_DEFAULT);
#ifdef DSLIBRIS_DEBUG
      advance_perf_.load_ms += osGetTime() - advance_load_begin;
#endif
      if (!error) {
        primary_loaded = true;
        primary_advance = face->glyph->advance.x >> 6;
        bool ghost = IsGhostGlyph(ucs, face->glyph);
        if (!ghost) {
          u8 advance = face->glyph->advance.x >> 6;
          faceAdvanceCache.insert(std::make_pair(cache_key, advance));
          return advance;
        }
        needs_fallback = true;
      }
    }
#endif

    if (needs_fallback && fallback_count_ > 0) {
      FONT_ADVANCE_COUNT(fallback_searches);
      FT_Face fb = FindFallbackFace(ucs);
      if (fb) {
        SetFacePixelSize(fb, face->size->metrics.y_ppem);
#ifdef ADVANCE_NO_CACHE
        {
          const int hmtx_px = FallbackAdvancePx(fb, FT_Get_Char_Index(fb, ucs));
          if (hmtx_px >= 0)
            return (u8)hmtx_px;
        }
        FONT_ADVANCE_COUNT(loads);
        PERF_TURN_COUNT(ft_loads);
#ifdef DSLIBRIS_DEBUG
      const u64 advance_load_begin = osGetTime();
#endif

        error = FT_Load_Char(fb, ucs, FT_LOAD_DEFAULT);
#ifdef DSLIBRIS_DEBUG
      advance_perf_.load_ms += osGetTime() - advance_load_begin;
#endif
        if (!error)
          return fb->glyph->advance.x >> 6;
#else
        const u32 fb_cache_key = GlyphCacheKey(ucs, fb);
        auto &fbAdvanceCache = advanceCache[fb];
        auto fb_iter = fbAdvanceCache.find(fb_cache_key);
        if (fb_iter != fbAdvanceCache.end()) {
          FONT_ADVANCE_COUNT(fallback_hits);
          if (fb_cache_key == cache_key)
            faceAdvanceCache.insert(std::make_pair(cache_key, fb_iter->second));
          return fb_iter->second;
        }

        {
          const int hmtx_px = FallbackAdvancePx(fb, FT_Get_Char_Index(fb, ucs));
          if (hmtx_px >= 0) {
            u8 advance = (u8)hmtx_px;
            fbAdvanceCache.insert(std::make_pair(fb_cache_key, advance));
            if (fb_cache_key == cache_key)
              faceAdvanceCache.insert(std::make_pair(cache_key, advance));
            return advance;
          }
        }

        FONT_ADVANCE_COUNT(loads);
        PERF_TURN_COUNT(ft_loads);
#ifdef DSLIBRIS_DEBUG
      const u64 advance_load_begin = osGetTime();
#endif

        error = FT_Load_Char(fb, ucs, FT_LOAD_DEFAULT);
#ifdef DSLIBRIS_DEBUG
      advance_perf_.load_ms += osGetTime() - advance_load_begin;
#endif
        if (!error) {
          u8 advance = fb->glyph->advance.x >> 6;
          fbAdvanceCache.insert(std::make_pair(fb_cache_key, advance));
          if (fb_cache_key == cache_key)
            faceAdvanceCache.insert(std::make_pair(cache_key, advance));
          return advance;
        }
#endif
      }
    }
    // A mapped ghost without a usable fallback still renders on the primary.
    if (primary_loaded) {
#ifndef ADVANCE_NO_CACHE
      faceAdvanceCache.insert(std::make_pair(cache_key, primary_advance));
#endif
      return primary_advance;
    }
  }

  FONT_ADVANCE_COUNT(unresolved);
  return 0;
}

u8 FontManager::GetStringWidth(const char *txt, FT_Face face) {
  if (!txt)
    return 0;

  const size_t len = strlen(txt);
  int width = 0;
  size_t offset = 0;
  while (offset < len) {
    u32 ucs = 0;
    u8 bytes = parent->GetCharCode(txt + offset, len - offset, &ucs);
    if (bytes == 0) {
      offset++;
      continue;
    }
    width += GetAdvance(ucs, face);
    offset += bytes;
  }

  if (width < 0)
    return 0;
  if (width > 255)
    return 255;
  return (u8)width;
}

u8 FontManager::GetHeight() {
  // Rows of a page share one height whatever their style: the paginator asks
  // while bold or monospace is active, the renderer does not.
  const u8 style = (u8)parent->GetStyle();
  FT_Face face = GetFace(style == TEXT_STYLE_BROWSER ? style
                                                     : TEXT_STYLE_REGULAR);
  if (!face || !face->size)
    return 0;
  return (face->size->metrics.height >> 6);
}

u8 FontManager::GetAscent() {
  FT_Face face = GetFace((u8)parent->GetStyle());
  if (!face || !face->size)
    return 0;
  return (u8)(face->size->metrics.ascender >> 6);
}

u8 FontManager::GetDescent() {
  FT_Face face = GetFace((u8)parent->GetStyle());
  if (!face || !face->size)
    return 0;
  return (u8)((-face->size->metrics.descender) >> 6);
}

std::string FontManager::GetFontName(u8 style) {
  FT_Face face = GetFace(style);
  if (!face)
    return "";
  return std::string(face->family_name) + " " +
         std::string(face->style_name);
}

bool FontManager::GetFontName(std::string &s) {
  FT_Face face = GetFace((u8)parent->GetStyle());
  if (!face)
    return false;
  const char *name = FT_Get_Postscript_Name(face);
  if (!name)
    return false;
  s = name;
  return true;
}

void FontManager::SetFontFile(const char *path, u8 style) {
  if (style >= faces.size() || !path || !*path)
    return;
  if (!strcmp(filenames[style].c_str(), path))
    return;
  const std::string previous = filenames[style];
  filenames[style] = std::string(path);
  if (!library)
    return;
  FT_Error err = CreateFace(style);
  if (err) {
    // Keep runtime/prefs consistency: do not leave a filename selected when
    // the face could not be created.
    filenames[style] = previous;
    face_load_attempted_[style] = faces[style] != NULL;
  }
}

std::string FontManager::GetFontFile(u8 style) { return filenames[style]; }

long FontManager::GetFontFileSize(const std::string &name) const {
  struct stat info;
  return stat(ResolveFontPath(fontdir_, name).c_str(), &info) == 0
             ? (long)info.st_size
             : -1;
}

void FontManager::SetPixelSize(u8 size) {
  size = (u8)ClampTextPixelSize((int)size);
  if (size == pixelsize)
    return;
  pixelsize = size;
  if (parent)
    parent->pixelsize = size;
  if (ftc) {
    imagetype.height = pixelsize;
    imagetype.width = pixelsize;
  }
  // Faces are resized on first use. Temporary browser sizes must not resize
  // all reader faces that will not be used by this draw.
}

int FontManager::GetPixelSize() const { return pixelsize; }
u32 FontManager::GetRevision() const { return font_revision_; }

bool FontManager::LoadFallbackFont(const char *path) {
  if (!path || !*path)
    return false;
  if (fallback_count_ >= kMaxFallbackFaces) {
    printf("[WARN] Fallback font limit reached (%d)\n", kMaxFallbackFaces);
    DBG_LOGF(parent ? parent->reporter_ : nullptr,
             "[WARN] Fallback font limit reached (%d)", kMaxFallbackFaces);
    return false;
  }

  int slot = -1;
  for (int i = 0; i < kMaxFallbackFaces; i++) {
    if (!fallback_faces_[i]) {
      slot = i;
      break;
    }
  }
  if (slot < 0)
    return false;
  return SetFallbackFile(slot, path);
}

bool FontManager::SetFallbackFile(int index, const char *path) {
  if (index < 0 || index >= kMaxFallbackFaces || !path || !*path)
    return false;

  if (!library) {
    fallback_filenames_[index] = path;
    return true;
  }
  const std::string resolved = ResolveFontPath(fontdir_, path);
  if (!FileReadable(resolved.c_str())) {
    printf("[WARN] Fallback font not found: %s\n", resolved.c_str());
    return false;
  }

  FT_Face face = nullptr;
  FallbackStream *stream = nullptr;
  FT_Error err = OpenFallbackFace(index, resolved, &face, &stream);
  if (err || !face) {
    printf("[FAIL] Fallback font(%d): %s\n", err, resolved.c_str());
    FreeFallbackStream(stream);
    return false;
  }

  err = FT_Select_Charmap(face, FT_ENCODING_UNICODE);
  if (err) {
    printf("[FAIL] Fallback charmap(%d): %s\n", err, resolved.c_str());
    FT_Done_Face(face);
    FreeFallbackStream(stream);
    return false;
  }

  err = FT_Set_Pixel_Sizes(face, 0, pixelsize);
  if (err) {
    printf("[FAIL] Fallback pixel size(%d): %s\n", err, resolved.c_str());
    FT_Done_Face(face);
    FreeFallbackStream(stream);
    return false;
  }

  Cache *new_cache = new (std::nothrow) Cache();
  if (!new_cache) {
    FT_Done_Face(face);
    FreeFallbackStream(stream);
    return false;
  }

  // The primary faces cache glyphs that came from a fallback, and characters
  // that no font had. Both may change now.
  ClearCache();
  FT_Face old_face = fallback_faces_[index];
  if (old_face) {
    ClearCache(old_face);
    std::map<FT_Face, Cache *>::iterator it = textCache.find(old_face);
    if (it != textCache.end()) {
      delete it->second;
      textCache.erase(it);
    }
    advanceCache.erase(old_face);
    fallback_hmtx_.erase(old_face);
    FT_Done_Face(old_face);
    FreeFallbackStream(fallback_streams_[index]);
    fallback_streams_[index] = nullptr;
  }

  fallback_faces_[index] = face;
  fallback_streams_[index] = stream;
  ++font_revision_;
  fallback_filenames_[index] = std::string(path);
  textCache[face] = new_cache;
  if (index + 1 > fallback_count_)
    fallback_count_ = index + 1;

  printf("[OK] Fallback font[%d]: %s\n", index, resolved.c_str());
  DBG_LOGF(parent ? parent->reporter_ : nullptr,
           "[OK] Fallback font[%d]: %s", index, resolved.c_str());
  return true;
}

void FontManager::UnloadFallbackFonts() {
  if (fallback_count_ > 0)
    ClearCache();
  for (int i = 0; i < kMaxFallbackFaces; i++) {
    fallback_filenames_[i].clear();
    FT_Face face = fallback_faces_[i];
    if (!face)
      continue;
    ClearCache(face);
    std::map<FT_Face, Cache *>::iterator it = textCache.find(face);
    if (it != textCache.end()) {
      delete it->second;
      textCache.erase(it);
    }
    advanceCache.erase(face);
    fallback_hmtx_.erase(face);
    FT_Done_Face(face);
    FreeFallbackStream(fallback_streams_[i]);
    fallback_streams_[i] = nullptr;
    fallback_faces_[i] = nullptr;
    ++font_revision_;
  }
  fallback_count_ = 0;
}

int FontManager::GetFallbackCount() const { return fallback_count_; }

std::string FontManager::GetFallbackFile(int index) const {
  if (index < 0 || index >= kMaxFallbackFaces)
    return std::string();
  return fallback_filenames_[index];
}

bool FontManager::IsFallbackFace(FT_Face face) const {
  for (int i = 0; i < kMaxFallbackFaces; i++) {
    if (fallback_faces_[i] == face)
      return true;
  }
  return false;
}

int FontManager::FallbackAdvancePx(FT_Face fb, FT_UInt glyph_index) {
  // Variable fonts apply HVAR/gvar deltas and unhinted rounding that hmtx
  // alone does not reproduce (Noto Hebrew/Arabic differ by up to 1 px).
  if (!fb || !fb->size || FT_HAS_MULTIPLE_MASTERS(fb))
    return -1;
  FallbackHmtx &m = fallback_hmtx_[fb];
  if (!m.tried) {
    m.tried = true;
    FT_ULong hhea_len = 0, hmtx_len = 0;
    if (FT_Load_Sfnt_Table(fb, FT_MAKE_TAG('h', 'h', 'e', 'a'), 0, NULL,
                           &hhea_len) == 0 &&
        FT_Load_Sfnt_Table(fb, FT_MAKE_TAG('h', 'm', 't', 'x'), 0, NULL,
                           &hmtx_len) == 0 &&
        hhea_len >= 36 && hmtx_len >= 4 && hmtx_len <= 4u * 1024u * 1024u) {
      unsigned char hhea[64];
      FT_ULong want = hhea_len < sizeof(hhea) ? hhea_len : sizeof(hhea);
      if (FT_Load_Sfnt_Table(fb, FT_MAKE_TAG('h', 'h', 'e', 'a'), 0, hhea,
                             &want) == 0 &&
          sfnt_advance::ParseNumHMetrics(hhea, want, &m.num_h_metrics)) {
        m.hmtx.assign((size_t)hmtx_len, 0);
        FT_ULong got = hmtx_len;
        m.ok = FT_Load_Sfnt_Table(fb, FT_MAKE_TAG('h', 'm', 't', 'x'), 0,
                                  m.hmtx.data(), &got) == 0 &&
               got == hmtx_len;
        if (!m.ok) {
          std::vector<unsigned char>().swap(m.hmtx);
        }
      }
    }
  }
  if (!m.ok)
    return -1;
  uint16_t width = 0;
  if (!sfnt_advance::LookupAdvanceWidth(m.hmtx.data(), m.hmtx.size(),
                                        m.num_h_metrics, glyph_index, &width) ||
      width == 0) // FreeType reports a nonzero advance for some zero-width entries
    return -1;
  return sfnt_advance::ScaledAdvancePx(width,
                                       (int32_t)fb->size->metrics.x_scale);
}

FT_Face FontManager::FindFallbackFace(u32 ucs) {
  for (int i = 0; i < kMaxFallbackFaces; i++) {
    if (fallback_faces_[i] && FT_Get_Char_Index(fallback_faces_[i], ucs))
      return fallback_faces_[i];
  }
  return nullptr;
}

static bool FilenameMatchesCjkPattern(const char *filename) {
  if (!filename)
    return false;
  for (int i = 0; i < paths::kCjkFontPatternCount; i++) {
    if (strstr(filename, paths::kCjkFontPatterns[i]))
      return true;
  }
  return false;
}

static void AutoLoadFallbackFontsFromDir(FontManager *fm, const std::string &font_dir,
                                         int *loaded) {
  if (!fm || !loaded || font_dir.empty())
    return;

  DIR *dp = opendir(font_dir.c_str());
  if (!dp)
    return;

  struct dirent *ent;
  while ((ent = readdir(dp)) && *loaded < FontManager::kMaxFallbackFaces) {
    if (ent->d_type == DT_DIR)
      continue;
    const char *name = ent->d_name;
    const char *ext = strrchr(name, '.');
    if (!ext || (strcmp(ext, ".ttf") && strcmp(ext, ".otf") && strcmp(ext, ".ttc")))
      continue;
    if (!FilenameMatchesCjkPattern(name))
      continue;

    bool already_loaded = false;
    for (int i = 0; i < FontManager::kMaxFallbackFaces; i++) {
      const std::string existing = fm->GetFallbackFile(i);
      if (existing.empty())
        continue;
      const char *existing_base = strrchr(existing.c_str(), '/');
      existing_base = existing_base ? existing_base + 1 : existing.c_str();
      if (!strcmp(existing_base, name)) {
        already_loaded = true;
        break;
      }
    }
    if (already_loaded)
      continue;

    std::string full_path = font_dir + "/" + name;
    if (fm->LoadFallbackFont(full_path.c_str()))
      (*loaded)++;
  }

  closedir(dp);
}

void FontManager::AutoLoadCjkFallbackFonts() {
  if (!library)
    return;
  std::vector<std::string> search_dirs;
  GetFallbackFontSearchDirs(fontdir_, paths::GetFontDir().c_str(), &search_dirs);
  int loaded = 0;
  for (size_t i = 0; i < search_dirs.size() && loaded < kMaxFallbackFaces; i++)
    AutoLoadFallbackFontsFromDir(this, search_dirs[i], &loaded);

  if (loaded > 0) {
    printf("[OK] Auto-loaded %d CJK fallback font(s)\n", loaded);
    DBG_LOGF(parent ? parent->reporter_ : nullptr,
             "[OK] Auto-loaded %d CJK fallback font(s)", loaded);
  }
}

void FontManager::SetFontDir(const std::string &dir) { fontdir_ = dir; }
const std::string &FontManager::GetFontDir() const { return fontdir_; }

#undef FONT_ADVANCE_COUNT
