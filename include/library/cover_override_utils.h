#pragma once

#include <string>
#include <vector>

namespace cover_override_utils {

std::vector<std::string> BuildBookCandidates(const std::string &book_path);
std::vector<std::string> BuildStemCandidates(const std::string &stem_path);
// Sibling "Foo.<ext>" candidates next to the folder, best extension first.
std::vector<std::string> BuildFolderCandidates(const std::string &folder_path);
// Priority of a file inside folder "Foo": lower is better, -1 if not an icon.
// Order: Foo.*, folder.*, cover.*, icon.*, any .ico (names case-insensitive;
// extensions jpg, jpeg, png, gif, ico break ties in that order).
int FolderIconRank(const std::string &file_name,
                   const std::string &folder_name);
// Lists the folder once and returns the best-ranked regular file, or "".
std::string FindFolderIcon(const std::string &folder_path);

} // namespace cover_override_utils
