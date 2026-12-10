#include "library/cover_override_utils.h"

#include <algorithm>
#include <dirent.h>
#include <sys/stat.h>
#include <utility>

namespace cover_override_utils {

std::vector<std::string> BuildStemCandidates(const std::string &stem_path) {
  std::vector<std::string> result;
  if (stem_path.empty() || stem_path[stem_path.size() - 1] == '/')
    return result;
  const char *extensions[] = {".jpg", ".jpeg", ".png", ".JPG", ".JPEG", ".PNG"};
  for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); ++i)
    result.push_back(stem_path + extensions[i]);
  return result;
}

namespace {

const char *const kFolderIconExtensions[] = {"jpg", "jpeg", "png", "gif", "ico"};
const size_t kFolderIconExtensionCount =
    sizeof(kFolderIconExtensions) / sizeof(kFolderIconExtensions[0]);
const char *const kFolderIconStems[] = {"folder", "cover", "icon"};

std::string Lower(const std::string &value) {
  std::string result = value;
  for (size_t i = 0; i < result.size(); ++i)
    if (result[i] >= 'A' && result[i] <= 'Z')
      result[i] = (char)(result[i] - 'A' + 'a');
  return result;
}

std::string TrimmedFolder(const std::string &folder_path) {
  std::string folder = folder_path;
  while (!folder.empty() && folder[folder.size() - 1] == '/')
    folder.erase(folder.size() - 1);
  return folder;
}

std::string BaseName(const std::string &path) {
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

// Sibling "Foo.<ext>" candidates, extensions in priority order, lowercase
// before uppercase. Icons inside the folder are found by FindFolderIcon.
std::vector<std::string> BuildFolderCandidates(const std::string &folder_path) {
  const std::string folder = TrimmedFolder(folder_path);
  std::vector<std::string> result;
  if (folder.empty())
    return result;
  for (size_t i = 0; i < kFolderIconExtensionCount; ++i) {
    const std::string lower = kFolderIconExtensions[i];
    std::string upper = lower;
    for (size_t c = 0; c < upper.size(); ++c)
      upper[c] = (char)(upper[c] - 'a' + 'A');
    result.push_back(folder + "." + lower);
    result.push_back(folder + "." + upper);
  }
  return result;
}

int FolderIconRank(const std::string &file_name,
                   const std::string &folder_name) {
  const size_t dot = file_name.find_last_of('.');
  if (dot == std::string::npos)
    return -1;
  const std::string ext = Lower(file_name.substr(dot + 1));
  size_t ext_index = kFolderIconExtensionCount;
  for (size_t i = 0; i < kFolderIconExtensionCount; ++i)
    if (ext == kFolderIconExtensions[i])
      ext_index = i;
  if (ext_index == kFolderIconExtensionCount)
    return -1;
  const std::string stem = Lower(file_name.substr(0, dot));
  int tier = -1;
  if (stem == Lower(folder_name))
    tier = 0;
  for (size_t i = 0; tier < 0 && i < sizeof(kFolderIconStems) /
                                         sizeof(kFolderIconStems[0]);
       ++i)
    if (stem == kFolderIconStems[i])
      tier = (int)i + 1;
  if (tier < 0 && ext == "ico")
    tier = 4;
  if (tier < 0)
    return -1;
  return tier * (int)kFolderIconExtensionCount + (int)ext_index;
}

std::string FindFolderIcon(const std::string &folder_path) {
  const std::string folder = TrimmedFolder(folder_path);
  if (folder.empty())
    return std::string();
  const std::string base = BaseName(folder);
  DIR *dp = opendir(folder.c_str());
  if (!dp)
    return std::string();
  std::vector<std::pair<int, std::string> > found;
  struct dirent *entry;
  while ((entry = readdir(dp)) != NULL) {
    if (entry->d_type == DT_DIR)
      continue;
    const int rank = FolderIconRank(entry->d_name, base);
    if (rank >= 0)
      found.push_back(std::make_pair(rank, std::string(entry->d_name)));
  }
  closedir(dp);
  std::sort(found.begin(), found.end());
  for (size_t i = 0; i < found.size(); ++i) {
    const std::string path = folder + "/" + found[i].second;
    struct stat st;
    if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode))
      return path;
  }
  return std::string();
}

std::vector<std::string> BuildBookCandidates(const std::string &book_path) {
  const size_t slash = book_path.find_last_of('/');
  const size_t dot = book_path.find_last_of('.');
  const size_t stem_end = dot != std::string::npos &&
                                  (slash == std::string::npos || dot > slash)
                              ? dot
                              : book_path.size();
  return BuildStemCandidates(book_path.substr(0, stem_end));
}

} // namespace cover_override_utils
