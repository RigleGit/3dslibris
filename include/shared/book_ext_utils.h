#pragma once

#include "shared/string_utils.h"

// Filename families for formats that share one parser under several
// extensions. Keep every extension check for these formats here so detection,
// dispatch, covers, metadata and caches agree on the same set.
namespace book_ext_utils {

// PalmDB MOBI containers: .mobi, .prc and legacy .azw share the MOBI parser.
// .azw3 (KF8-only) is not listed: its text needs SKEL/FRAG reconstruction.
inline bool IsMobiFamily(const char *name) {
  return HasExtCI(name, ".mobi") || HasExtCI(name, ".prc") ||
         HasExtCI(name, ".azw");
}

// FB2 stored inside a ZIP archive (.fbz or .fb2.zip).
inline bool IsZippedFb2(const char *name) {
  return HasExtCI(name, ".fbz") || HasExtCI(name, ".fb2.zip");
}

// Any FictionBook file, plain or zipped.
inline bool IsFb2Family(const char *name) {
  return HasExtCI(name, ".fb2") || IsZippedFb2(name);
}

} // namespace book_ext_utils
