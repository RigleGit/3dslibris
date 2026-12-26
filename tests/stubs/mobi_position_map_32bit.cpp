// The 3DS has a 32-bit size_t and the host a 64-bit one, so products that wrap
// on the console look right in host tests. This compiles the production source
// a second time with a 32-bit size_t, under another namespace so that both
// versions can be linked together. System headers come first, untouched.
#include <new>
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

#define size_t uint32_t
#define mobi_position_map mobi_position_map_32bit
#include "../../source/formats/mobi/mobi_position_map.cpp"
#undef mobi_position_map
#undef size_t
