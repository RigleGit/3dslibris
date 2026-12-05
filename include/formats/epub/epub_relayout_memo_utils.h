/*
    3dslibris - epub_relayout_memo_utils.h
    Layout-independent EPUB results kept across a relayout of the same file.

    Everything held here is a function of the archive bytes alone (package,
    CSS rule maps, ZIP central directory offsets, TOC entries, image
    dimensions); none of it depends on font size, margins or other layout
    settings. The slot holds at most one book, is keyed by path + size +
    mtime, and is dropped on book switch, return to the library, a non-EPUB
    open, low memory or any identity mismatch.
*/

#pragma once

#include "formats/epub/epub_ncx_parser.h"

#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace epub_relayout_memo {

struct Identity {
  std::string path;
  long long size;
  long long mtime;
  Identity() : size(-1), mtime(-1) {}
  bool Valid() const { return !path.empty() && size >= 0; }
  bool Matches(const Identity &other) const {
    return Valid() && other.Valid() && path == other.path &&
           size == other.size && mtime == other.mtime;
  }
};

struct ImageProbe {
  int width;
  int height;
  std::string resolved_path; // path after SVG-wrapper resolution
  ImageProbe() : width(0), height(0) {}
};
typedef std::unordered_map<std::string, ImageProbe> ImageMap;

struct TocMemo {
  bool loaded;
  std::vector<toc_entry_t> entries;
  TocMemo() : loaded(false) {}
};

// Upper bound for the retained bytes: a quarter of the reflow residency budget
// (512 KiB on New 3DS where the budget is 2 MiB, 128 KiB on Old 3DS where it
// is 512 KiB). A budget of zero disables retention.
inline size_t ByteBudget(size_t residency_budget) {
  return residency_budget / 4;
}
inline bool WithinBudget(size_t estimate, size_t budget) {
  return budget != 0 && estimate <= budget;
}

inline size_t EstimateImages(const ImageMap &images) {
  size_t bytes = 0;
  for (const auto &item : images)
    bytes += 64 + item.first.capacity() + item.second.resolved_path.capacity();
  return bytes;
}
inline size_t EstimateToc(const TocMemo &toc) {
  size_t bytes = 0;
  for (const toc_entry_t &entry : toc.entries)
    bytes += sizeof(toc_entry_t) + entry.href.capacity() + entry.title.capacity();
  return bytes;
}

// The slot owns an opaque payload so that this header needs no parser types
// and clearing it never links against the EPUB parser.
inline std::shared_ptr<void> &Slot() {
  static std::shared_ptr<void> slot;
  return slot;
}
inline size_t &SlotBytes() {
  static size_t bytes = 0;
  return bytes;
}
// Free heap below this is memory pressure: the retained results go first.
inline bool UnderMemoryPressure(unsigned long long free_heap_bytes) {
  return free_heap_bytes < 8ULL * 1024ULL * 1024ULL;
}
inline ImageMap *&ActiveImages() {
  static ImageMap *active = NULL;
  return active;
}
inline void Clear() {
  ActiveImages() = NULL;
  Slot().reset();
  SlotBytes() = 0;
}

} // namespace epub_relayout_memo
