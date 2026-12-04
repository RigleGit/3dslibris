/* 3dslibris: hand-written replacement for DjVuLibre's autoconf config.h.
 * Targets devkitARM/newlib/libctru only. Decoder-only use through ddjvuapi.h.
 * The libdjvu objects are built with -fexceptions (see
 * scripts/build_djvulibre.sh); ddjvuapi.cpp catches every exception, so none
 * reaches the application, which is built with -fno-exceptions. */
#define HAVE_NAMESPACES 1
#define HAVE_EXCEPTIONS 1
#define HAVE_PTHREAD 1
#define HAVE_STDINT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STDDEF_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_DIRENT_H 1
#define HAVE_STRERROR 1
#define HAVE_VSNPRINTF 1
#define HAVE_SNPRINTF 1
#define HAVE_WCHAR_H 1
#define HAVE_WCHAR_T 1
#define HAVE_WCTYPE_H 1
#define HAVE_ISWSPACE 1
#define HAVE_WCRTOMB 1
#define HAVE_MBSTATE_T 1
#define HAVE_LONG_LONG_INT 1
#define HAVE_STDINCLUDES 1
#define HAVE_BOOL 1
#define HAS_WCHAR 1
#define HAS_WCTYPE 1
#define HAS_MBSTATE 1
#define UNIX 1
#define DJVULIBRE_VERSION "3.5.29"
#define HAS_MEMMAP 0
#define DJVU_RUN_THREADS_SYNCHRONOUSLY 1
