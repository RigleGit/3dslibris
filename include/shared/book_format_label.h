#pragma once

#include "shared/app_flow_utils.h"
#include "shared/book_ext_utils.h"

// The file's format as book information shows it. format_t only names the
// reader that opens it.
inline const char *BookFormatLabel(const char *filename) {
  if (!filename)
    return "Unknown";
  const app_flow_utils::MuPdfDocumentKind kind =
      app_flow_utils::DetectMuPdfDocumentKind(filename);
  if (kind != app_flow_utils::MuPdfDocumentKind::Unknown)
    return app_flow_utils::GetMuPdfDocumentLabel(kind);
  if (HasExtCI(filename, ".epub"))
    return "EPUB";
  if (HasExtCI(filename, ".cbz"))
    return "CBZ";
  if (book_ext_utils::IsDjvu(filename))
    return "DjVu";
  if (book_ext_utils::IsFb2Family(filename))
    return "FB2";
  if (book_ext_utils::IsMobiFamily(filename))
    return "MOBI";
  if (book_ext_utils::IsDocx(filename))
    return "DOCX";
  if (HasExtCI(filename, ".txt"))
    return "TXT";
  if (HasExtCI(filename, ".md") || HasExtCI(filename, ".markdown"))
    return "MD";
  if (HasExtCI(filename, ".rtf"))
    return "RTF";
  if (HasExtCI(filename, ".odt"))
    return "ODT";
  return "Unknown";
}
