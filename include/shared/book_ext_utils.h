#pragma once

#include "shared/string_utils.h"

// Filename families for formats that share one parser under several
// extensions. Keep every extension check for these formats here so detection,
// dispatch, covers, metadata and caches agree on the same set.
namespace book_ext_utils {

// PalmDB MOBI containers: .mobi, .prc, .azw and .azw3 share the MOBI parser
// (a KF8-only book is rebuilt by mobi_kf8 inside the same parser).
inline bool IsMobiFamily(const char *name) {
  return HasExtCI(name, ".mobi") || HasExtCI(name, ".prc") ||
         HasExtCI(name, ".azw") || HasExtCI(name, ".azw3");
}

// FB2 stored inside a ZIP archive (.fbz or .fb2.zip).
inline bool IsZippedFb2(const char *name) {
  return HasExtCI(name, ".fbz") || HasExtCI(name, ".fb2.zip");
}

// DjVu documents (.djvu, .djv). Opened through the fixed-layout CBZ viewer.
inline bool IsDjvu(const char *name) {
  return HasExtCI(name, ".djvu") || HasExtCI(name, ".djv");
}

// Any FictionBook file, plain or zipped.
inline bool IsFb2Family(const char *name) {
  return HasExtCI(name, ".fb2") || IsZippedFb2(name);
}

// Word documents and templates, with or without macros: the same package.
inline bool IsDocx(const char *name) {
  return HasExtCI(name, ".docx") || HasExtCI(name, ".docm") ||
         HasExtCI(name, ".dotx") || HasExtCI(name, ".dotm");
}

} // namespace book_ext_utils
