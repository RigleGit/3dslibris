#include "formats/common/page_cache_utils.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <utime.h>
#include <vector>

namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

void ExpectTrue(const char *label, bool value) {
  if (!value)
    Fail(std::string(label) + ": expected true");
}

void ExpectFalse(const char *label, bool value) {
  if (value)
    Fail(std::string(label) + ": expected false");
}

void ExpectEq(const char *label, const std::string &actual,
              const std::string &expected) {
  if (actual != expected) {
    Fail(std::string(label) + ": expected '" + expected + "', got '" + actual +
         "'");
  }
}

FILE *OpenTempFile(char *path_template) {
  int fd = mkstemp(path_template);
  if (fd < 0)
    Fail("mkstemp failed");
  FILE *fp = fdopen(fd, "w+b");
  if (!fp) {
    close(fd);
    Fail("fdopen failed");
  }
  return fp;
}

page_cache_utils::PageCacheLayoutParams SampleParams() {
  page_cache_utils::PageCacheLayoutParams params;
  params.file_size = 1111;
  params.file_mtime = 2222;
  params.pixel_size = 15;
  params.line_spacing = 4;
  params.paragraph_spacing = 2;
  params.paragraph_indent = 1;
  params.orientation = 0;
  params.margin_left = 8;
  params.margin_right = 9;
  params.margin_top = 10;
  params.margin_bottom = 11;
  params.regular_font = "fonts/regular.bcfnt";
  return params;
}

void TestBuildPathStable() {
  page_cache_utils::PageCacheLayoutParams params = SampleParams();
  const std::string path1 = page_cache_utils::BuildPageCachePath(
      "sdmc:/3ds/3dslibris/cache/epub", ".epc", "/books/sample.epub", params);
  const std::string path2 = page_cache_utils::BuildPageCachePath(
      "sdmc:/3ds/3dslibris/cache/epub", ".epc", "/books/sample.epub", params);
  ExpectFalse("path should not be empty", path1.empty());
  ExpectEq("path should be stable", path1, path2);

  params.margin_left++;
  const std::string path3 = page_cache_utils::BuildPageCachePath(
      "sdmc:/3ds/3dslibris/cache/epub", ".epc", "/books/sample.epub", params);
  ExpectFalse("path should change when params change", path1 == path3);
}

void TestEffectiveLayoutKeepsExistingCacheKey() {
  char book_path[] = "/tmp/3dslibris-layout-key-XXXXXX";
  FILE *fp = OpenTempFile(book_path);
  const std::vector<char> contents(1111, 'a');
  ExpectTrue("write book identity fixture",
             fwrite(contents.data(), 1, contents.size(), fp) == contents.size());
  ExpectTrue("close book identity fixture", fclose(fp) == 0);
  struct utimbuf timestamps = {2222, 2222};
  ExpectTrue("set stable book timestamp", utime(book_path, &timestamps) == 0);
  const page_cache_utils::PageCacheLayoutParams params =
      page_cache_utils::BuildLayoutParams(book_path, 15, 4, 2, 1, 2,
                                          8, 9, 10, 11, "fonts/regular.bcfnt");
  std::remove(book_path);
  ExpectEq("effective values keep the persistent cache identity",
           page_cache_utils::BuildPageCachePath("/cache/epub", ".epc",
                                                "/books/sample.epub", params),
           std::string("/cache/epub/eb7318cd002be8de.epc"));
}

void TestBuildPathVariantToken() {
  page_cache_utils::PageCacheLayoutParams params = SampleParams();
  params.variant_token = "0";
  const std::string path1 = page_cache_utils::BuildPageCachePath(
      "sdmc:/3ds/3dslibris/cache/mobi", ".mpc", "/books/sample.mobi", params);
  params.variant_token = "1";
  const std::string path2 = page_cache_utils::BuildPageCachePath(
      "sdmc:/3ds/3dslibris/cache/mobi", ".mpc", "/books/sample.mobi", params);
  ExpectFalse("variant token should affect path", path1 == path2);
}

// The strings of an old MOBI cache: a 16-bit length, then the bytes.
void TestReadLengthPrefixedString() {
  char tmp_name[] = "/tmp/3dslibris-page-cache-string-XXXXXX";
  FILE *fp = OpenTempFile(tmp_name);

  const uint16_t length = 13;
  ExpectTrue("write fixture",
             fwrite(&length, 1, sizeof(length), fp) == sizeof(length) &&
                 fwrite("chapter title", 1, length, fp) == length);
  std::string value;
  ExpectTrue("seek to start", fseek(fp, 0, SEEK_SET) == 0);
  ExpectTrue("read bounded string",
             page_cache_utils::ReadLengthPrefixedString16(fp, 2048, true,
                                                          &value));
  ExpectEq("bounded string", value, "chapter title");

  ExpectTrue("seek to start", fseek(fp, 0, SEEK_SET) == 0);
  ExpectFalse("longer than the limit fails",
              page_cache_utils::ReadLengthPrefixedString16(fp, 12, true,
                                                           &value));
  // Reopen it: glibc may still serve the bytes it buffered before the cut.
  fclose(fp);
  ExpectTrue("truncate", truncate(tmp_name, 7) == 0);
  fp = fopen(tmp_name, "rb");
  ExpectTrue("reopen", fp != NULL);
  ExpectFalse("truncated string fails",
              page_cache_utils::ReadLengthPrefixedString16(fp, 2048, true,
                                                           &value));
  fclose(fp);
  std::remove(tmp_name);
}

void TestBuildPathDifferentBookPaths() {
  page_cache_utils::PageCacheLayoutParams params = SampleParams();
  const std::string p1 = page_cache_utils::BuildPageCachePath(
      "/cache/epub", ".epc", "/books/a.epub", params);
  const std::string p2 = page_cache_utils::BuildPageCachePath(
      "/cache/epub", ".epc", "/books/b.epub", params);
  ExpectFalse("different book paths produce different cache paths", p1 == p2);
}

} // namespace

int main() {
  TestBuildPathStable();
  TestEffectiveLayoutKeepsExistingCacheKey();
  TestBuildPathVariantToken();
  TestReadLengthPrefixedString();
  TestBuildPathDifferentBookPaths();
  return 0;
}
