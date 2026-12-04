/* 3dslibris: libc entry points libdjvu references that devkitARM does not
 * provide. GURL::expand_name() only reaches them for "~user" paths, which this
 * application never passes (it opens absolute sdmc: paths), so "no such user"
 * is the correct answer. */
#include <pwd.h>
#include <sys/types.h>

extern "C" {
struct passwd *getpwnam(const char *) { return 0; }
struct passwd *getpwuid(uid_t) { return 0; }
uid_t getuid(void) { return 0; }
}
