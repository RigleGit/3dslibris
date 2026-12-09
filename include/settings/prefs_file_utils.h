#pragma once
#include <cstdio>
#include <string>

namespace prefs_file_utils {
// Backup is used only when the primary is missing (interrupted replacement).
FILE *OpenForRead(const std::string &path, const std::string &backup);
// Consumes/closes fp. Never truncates the current preferences in place.
bool Commit(FILE *fp, const std::string &path, const std::string &temporary,
            const std::string &backup);
// Writes bytes into the existing temporary in place (no new clusters), then
// rotates with renames only: backup->spare, current->backup, temp->current,
// spare->temp. Never deletes a valid file.
bool CommitBytes(const char *data, size_t length, const std::string &path,
                 const std::string &temporary, const std::string &spare,
                 const std::string &backup);
}
