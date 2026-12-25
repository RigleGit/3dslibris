#pragma once

#include <string>

namespace settings {

bool ToggleSetting(bool current);
int NextCyclicSetting(int current, int count);
int NextTriStateOverride(int current);
// Text alignment: 0 editorial, 1 left, 2 justify. A book may also inherit (-1).
int NextTextAlignMode(int current, bool allow_inherit);
// Per-book hyphenation: automatic, off, then each language, and around again.
std::string NextHyphenationOverride(const std::string &current);

} // namespace settings
