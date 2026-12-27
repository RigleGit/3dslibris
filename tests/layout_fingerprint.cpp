// Prints one line per page: a hash of its tokens and of both drawn screens.
// Two builds that print the same lines lay out and draw every page alike.
// It also reopens each book and prints REOPEN DIFFERS if the tokens or
// chapters change, and prints the version of the page cache the book gets.
// Run through layout_fingerprint.sh; compare with layout_compare.sh.
#include "book/book.h"
#include "book/book_context.h"
#include "book/book_parser.h"
#include "book/page.h"
#include "formats/common/reflow_preparation.h"
#include "formats/epub/epub_page_cache.h"
#include "formats/fb2/fb2_page_cache.h"
#include "formats/mobi/mobi_page_cache.h"
#include "minizip/unzip.h"
#include "shared/app_flow_utils.h"
#include "shared/book_ext_utils.h"
#include "shared/stb_image_gif_utils.h"
#include "ui/text.h"
#include "ui/text_renderer.h"

#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>

// The integration recipe redirects these calls to observe them.
#undef unzOpen
#undef unzOpen2
#undef unzClose
#undef unzReadCurrentFile
extern "C" unzFile unzOpen(const char *);
extern "C" unzFile unzOpen2(const char *, zlib_filefunc_def *);
extern "C" int unzClose(unzFile);
extern "C" int unzReadCurrentFile(unzFile, void *, unsigned);
extern "C" int ObserveInlineZipRead(unzFile f, void *b, unsigned n) {
  return unzReadCurrentFile(f, b, n);
}
extern "C" unzFile ObserveInlineZipOpen(const char *p) { return unzOpen(p); }
extern "C" unzFile ObserveInlineZipOpen2(const char *p,
                                         zlib_filefunc_def *d) {
  return unzOpen2(p, d);
}
extern "C" int ObserveInlineZipClose(unzFile f) { return unzClose(f); }
namespace stb_image_gif_utils {
unsigned char *LoadFromMemoryForCoverTest(const unsigned char *, int, int *,
                                          int *, int *, int);
unsigned char *LoadFromMemory(const unsigned char *data, int size, int *width,
                              int *height, int *channels, int wanted) {
  return LoadFromMemoryForCoverTest(data, size, width, height, channels,
                                    wanted);
}
} // namespace stb_image_gif_utils

// Fatal in the app; the host has nobody to show the message to.
int halt(Text *, const char *message, int) {
  fprintf(stderr, "halt: %s\n", message ? message : "");
  exit(3);
}
// Declared and called by production but defined nowhere; the console linker
// drops the unused caller.
#ifdef TREE_DECLARES_SCRIPT_SCALE
__attribute__((weak)) float TextRenderer::GetScriptScale() const { return 1; }
#endif

namespace {

unsigned long long Hash(const void *data, size_t size) {
  const unsigned char *p = (const unsigned char *)data;
  unsigned long long h = 1469598103934665603ull;
  for (size_t i = 0; i < size; ++i)
    h = (h ^ p[i]) * 1099511628211ull;
  return h;
}

struct Config {
  int size;
  unsigned char orientation;
  int align;
  int spacing;
  bool images;
};

std::vector<unsigned long long> Stored(Book &book) {
  std::vector<unsigned long long> out;
  for (const ChapterEntry &ch : book.GetChapters()) {
    out.push_back(ch.page);
    out.push_back(ch.level);
    out.push_back(Hash(ch.title.data(), ch.title.size()));
  }
  out.push_back(book.GetChapters().size());
  for (int i = 0; i < book.GetPageCount(); ++i) {
    Page *page = book.GetPage(i);
    out.push_back(Hash(page->GetBuffer(), (size_t)page->GetLength() * 4));
  }
  return out;
}

void SetCacheDir(const std::string &dir) {
  epub_page_cache::SetCacheDirForTest(dir.c_str());
  mobi_page_cache::SetCacheDirForTest(dir.c_str());
  fb2_page_cache::SetCacheDirForTest(dir.c_str());
}

// Reads the header of the cache the app writes for this book, so that it works
// with any tree, whatever its code calls the version.
void PrintCacheVersion(Book &book, const std::string &name,
                       const std::string &dir) {
  mkdir(dir.c_str(), 0700);
  SetCacheDir(dir);
  const std::string path =
      std::string(book.GetFolderName()) + "/" + book.GetFileName();
  ReflowPreparation preparation;
  if (!preparation.Begin(&book, path))
    return;
  ReflowPreparation::Result result;
  do
    result = preparation.Step();
  while (result == ReflowPreparation::Pending);
  // A failed preparation can leave half a file behind: it is not a cache.
  if (result != ReflowPreparation::Complete)
    return;
  DIR *d = opendir(dir.c_str());
  if (!d)
    return;
  while (struct dirent *e = readdir(d)) {
    FILE *fp = fopen((dir + "/" + e->d_name).c_str(), "rb");
    if (!fp)
      continue;
    unsigned char h[6];
    const bool read = fread(h, 1, sizeof(h), fp) == sizeof(h);
    fclose(fp);
    // Magic "?PCG" and version, both little-endian.
    if (!read || h[0] != 'G' || h[1] != 'C' || h[2] != 'P')
      continue;
    const char *format = h[3] == 'E'   ? "EPUB"
                         : h[3] == 'M' ? "MOBI"
                         : h[3] == 'F' ? "FB2"
                                       : NULL;
    if (format)
      printf("CACHE %s %u %s\n", format, (unsigned)(h[4] | (h[5] << 8)),
             name.c_str());
  }
  closedir(d);
}

void Print(const std::string &folder, const std::string &name,
           const Config &c, const char *fonts, const std::string &probe_dir) {
  Text text;
  text.SetFontDir(fonts);
  if (text.Init() != 0) {
    fprintf(stderr, "fonts could not be loaded from %s\n", fonts);
    exit(1);
  }
  text.SetPixelSize((u8)c.size);
  text.SetOrientation(c.orientation);
  text.linespacing = c.spacing;
  const unsigned char paragraph_spacing = 1, paragraph_indent = 0;
  const bool yes = true, no_images = !c.images;
  BookContext ctx;
  ctx.text = &text;
  ctx.paragraph_spacing = &paragraph_spacing;
  ctx.paragraph_indent = &paragraph_indent;
  ctx.publisher_text_indent = &yes;
  ctx.publisher_block_margins = &yes;
  ctx.publisher_horizontal_margins = &yes;
  ctx.text_align_mode = &c.align;
  ctx.hyphenation = &yes;
  ctx.disable_ebook_images = &no_images;
  ctx.orientation = &c.orientation;
  Book book(ctx);
  book.SetFolderName(folder.c_str());
  book.SetFileName(name.c_str());
  book.format = app_flow_utils::DetectBookFormat(name.c_str());
  if (!probe_dir.empty()) {
    if (book.format == FORMAT_EPUB ||
        book_ext_utils::IsMobiFamily(name.c_str()) ||
        book_ext_utils::IsFb2Family(name.c_str()))
      PrintCacheVersion(book, name, probe_dir);
    return;
  }
  char label[256];
  snprintf(label, sizeof(label), "%s size=%d orient=%d align=%d ls=%d img=%d",
           name.c_str(), c.size, c.orientation, c.align, c.spacing,
           c.images ? 1 : 0);
  const int rc = book_parser::Open(&book);
  printf("%s rc=%d pages=%d chapters=%u\n", label, rc, book.GetPageCount(),
         (unsigned)book.GetChapters().size());
  for (size_t i = 0; i < book.GetChapters().size(); ++i) {
    const ChapterEntry &ch = book.GetChapters()[i];
    printf("%s chapter=%u page=%u level=%u %s\n", label, (unsigned)i,
           (unsigned)ch.page, (unsigned)ch.level, ch.title.c_str());
  }
  if (rc)
    return;
  const size_t bytes = (size_t)text.BufferStride() * text.BufferStride() * 2;
  for (int i = 0; i < book.GetPageCount(); ++i) {
    Page *page = book.GetPage(i);
    memset(text.screentop, 0xff, bytes);
    memset(text.screenbottom, 0xff, bytes);
    text.SetPixelSize((u8)c.size);
    page->Draw(&text);
    printf("%s page=%d tokens=%016llx first=%016llx second=%016llx\n", label,
           i, Hash(page->GetBuffer(), (size_t)page->GetLength() * 4),
           Hash(text.screentop, bytes), Hash(text.screenbottom, bytes));
  }
  // The second opening reads the cache the first one wrote, where there is one.
  const std::vector<unsigned long long> first = Stored(book);
  book.Close();
  const int again = book_parser::Open(&book);
  if (again) {
    printf("REOPEN DIFFERS %s rc=%d\n", label, again);
    return;
  }
  const std::vector<unsigned long long> second = Stored(book);
  if (second != first) {
    size_t i = 0;
    while (i < first.size() && i < second.size() && first[i] == second[i])
      ++i;
    printf("REOPEN DIFFERS %s pages=%d item=%u\n", label, book.GetPageCount(),
           (unsigned)i);
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 5) {
    fprintf(stderr, "usage: %s FONT_DIR CACHE_DIR FOLDER NAME\n", argv[0]);
    return 2;
  }
  SetCacheDir(argv[2]);
  const Config configs[] = {
      {12, 0, 0, 1, true},  {16, 0, 2, 3, true}, {20, 1, 0, 0, true},
      {14, 2, 2, 2, true},  {9, 2, 1, 1, false}, {18, 0, 1, 5, false},
      {11, 1, 2, 4, true},  {24, 2, 0, 1, true},
  };
  for (const Config &c : configs)
    Print(argv[3], argv[4], c, argv[1], "");
  Print(argv[3], argv[4], configs[0], argv[1],
        std::string(argv[2]) + "/probe");
  return 0;
}
