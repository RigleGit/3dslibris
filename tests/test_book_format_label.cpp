#include "shared/book_format_label.h"
#include "test_assert.h"

int main() {
  const struct {
    const char *file, *label;
  } cases[] = {
      {"a.epub", "EPUB"},    {"a.PDF", "PDF"},      {"a.xps", "XPS"},
      {"a.oxps", "XPS"},     {"a.cbz", "CBZ"},      {"a.djvu", "DjVu"},
      {"a.djv", "DjVu"},     {"a.fb2", "FB2"},      {"a.fbz", "FB2"},
      {"a.fb2.zip", "FB2"},  {"a.mobi", "MOBI"},    {"a.prc", "MOBI"},
      {"a.azw", "MOBI"},     {"a.azw3", "MOBI"},    {"a.txt", "TXT"},
      {"a.md", "MD"},        {"a.markdown", "MD"},  {"a.rtf", "RTF"},
      {"a.odt", "ODT"},      {"a.docx", "DOCX"},    {"a.docm", "DOCX"},
      {"a.dotx", "DOCX"},    {"a.zip", "Unknown"},  {"noext", "Unknown"},
  };
  for (const auto &c : cases)
    test::ExpectStrEq(c.file, BookFormatLabel(c.file), c.label);
  test::ExpectStrEq("no name", BookFormatLabel(nullptr), "Unknown");
  puts("PASS: book information names the file's format");
}
