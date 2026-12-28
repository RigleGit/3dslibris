/*
    3dslibris - epub_package_toc_utils.cpp

    EPUB package and TOC entry utility helpers extracted from epub.cpp.
*/

#include "formats/epub/epub_package_toc_utils.h"

#include <stdio.h>
#include <string.h>

#include "shared/debug_log.h"
#include "formats/epub/epub_limits.h"
#include "shared/path_utils.h"
#include "shared/status_reporter.h"
#include "shared/string_utils.h"

namespace {

static void EpubDiag(IStatusReporter *reporter, const char *fmt,
                     const char *arg = NULL) {
  if (!reporter || !fmt)
    return;
  char msg[192];
  if (arg)
    snprintf(msg, sizeof(msg), fmt, arg);
  else
    snprintf(msg, sizeof(msg), "%s", fmt);
  DBG_LOG(reporter, msg);
}

} // namespace

namespace epub_package_toc_utils {

bool LocateZipEntrySafe(unzFile uf, const std::string &entry_path,
                        IStatusReporter *reporter, const char *tag,
                        epub_zip_utils::ZipEntryIndex *index) {
  if (!uf || entry_path.empty())
    return false;
  const char *t = (tag && *tag) ? tag : "ZIP";
  bool ok = epub_zip_utils::LocateSafe(uf, entry_path, index);
  if (!ok && reporter) {
    char msg[128];
    snprintf(msg, sizeof(msg), "EPUB: %s locate miss path=%s", t,
             entry_path.c_str());
    DBG_LOG(reporter, msg);
  }
  return ok;
}

bool ReadZipEntryText(unzFile uf, const std::string &path, std::string &out,
                      IStatusReporter *reporter, const char *tag,
                      epub_zip_utils::ZipEntryIndex *index) {
  out.clear();
  const char *t = (tag && *tag) ? tag : "ZIP";
  {
    char msg[192];
    snprintf(msg, sizeof(msg), "EPUB: %s read begin %s", t, path.c_str());
    EpubDiag(reporter, msg);
  }
  if (path.empty())
    return false;
  bool ok =
      epub_zip_utils::ReadText(uf, path, out, epub_limits::kTocMaxBytes, index);
  if (!ok) {
    EpubDiag(reporter, "EPUB: %s read fail", t);
    return false;
  }
  {
    char msg[128];
    snprintf(msg, sizeof(msg), "EPUB: %s read ok bytes=%u", t,
             (unsigned)out.size());
    EpubDiag(reporter, msg);
  }
  return true;
}

std::string BuildDocPath(const std::string &opf_folder, const std::string &href) {
  if (opf_folder.empty())
    return NormalizePath(UrlDecode(href));
  return NormalizePath(opf_folder + "/" + UrlDecode(href));
}

bool FindManifestItemPath(epub_data_t &data, const std::string &id,
                          const std::string &opf_folder,
                          std::string &path_out) {
  for (auto item : data.manifest) {
    if (item->id == id) {
      path_out = BuildDocPath(opf_folder, item->href);
      return true;
    }
  }
  return false;
}

} // namespace epub_package_toc_utils
