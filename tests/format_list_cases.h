// The extensions each part of the app knows, checked against each other through
// the real functions. Included by test_book_parser_integration.cpp.
#include "formats/common/library_metadata.h"
#include "library/browser_warmup_utils.h"
#include "library/cover_preparation.h"
#include "reader/image_viewer_formats.h"
#include "shared/book_format_label.h"

extern std::string g_stub_pdf_parse_path;

namespace warmup_probe {
struct App {
  bool IsNew3dsDevice() const { return true; }
};
#include "cover_warmup_under_test.inc"
} // namespace warmup_probe

namespace {

enum Traits {
  kMeta = 1,        // title and author can be read
  kIdleIndex = 2,   // the library also reads them in the background
  kCover = 4,       // has a cover of its own
  kViewer = 8,      // pictures open in the image viewer
  kPageCache = 16,  // pages are kept on the SD card
  kFixed = 32,      // fixed layout
};

struct FormatCase {
  const char *ext;
  const char *sample; // "VAR/name": the file whose bytes stand for it
  format_t format;
  const char *label;
  unsigned traits;
};

std::string UpperAscii(std::string s) {
  for (size_t i = 0; i < s.size(); ++i)
    if (s[i] >= 'a' && s[i] <= 'z') s[i] -= 'a' - 'A';
  return s;
}

std::string SamplePath(const char *sample) {
  const std::string value(sample);
  const size_t slash = value.find('/');
  const std::string root = value.substr(0, slash);
  const char *dir = root == "books" ? nullptr : getenv(root.c_str());
  return (dir ? std::string(dir) : std::string(TEST_FIXTURES_DIR) + "/books") +
         value.substr(slash);
}

// Removes every file under `dir` and returns how many there were.
int EmptyCache(const std::string &dir) {
  int removed = 0;
  if (DIR *d = opendir(dir.c_str())) {
    while (dirent *entry = readdir(d)) {
      if (entry->d_name[0] == '.') continue;
      const std::string child = dir + "/" + entry->d_name;
      struct stat st;
      if (stat(child.c_str(), &st) != 0) continue;
      if (S_ISDIR(st.st_mode)) removed += EmptyCache(child);
      else if (remove(child.c_str()) == 0) ++removed;
    }
    closedir(d);
  }
  return removed;
}

void TestFormatListsAgree() {
  // DOCX, ODT, TXT, Markdown, RTF and DjVu have no page cache; DOCX, ODT and
  // the plain formats have no cover of their own (only a picture beside them).
  const unsigned kZip = kMeta | kCover | kPageCache | kViewer;
  const FormatCase cases[] = {
      {"epub", "books/basic.epub", FORMAT_EPUB, "EPUB", kZip | kIdleIndex},
      {"fb2", "books/basic.fb2", FORMAT_XHTML, "FB2", kZip},
      {"fbz", "TEST_FB2_ZIP_DIR/basic.fbz", FORMAT_XHTML, "FB2", kZip},
      {"fb2.zip", "TEST_FB2_ZIP_DIR/stored.fb2.zip", FORMAT_XHTML, "FB2", kZip},
      {"mobi", "TEST_MOBI_READING_DIR/palmdoc.mobi", FORMAT_XHTML, "MOBI", kZip},
      {"prc", "TEST_MOBI_READING_DIR/palmdoc.mobi", FORMAT_XHTML, "MOBI", kZip},
      {"azw", "TEST_MOBI_READING_DIR/palmdoc.mobi", FORMAT_XHTML, "MOBI", kZip},
      {"azw3", "TEST_KF8_DIR/kf8-book.azw3", FORMAT_XHTML, "MOBI", kZip},
      {"docx", "TEST_DOCX_READING_DIR/basic.docx", FORMAT_XHTML, "DOCX", kMeta | kViewer},
      {"docm", "TEST_DOCX_READING_DIR/basic.docx", FORMAT_XHTML, "DOCX", kMeta | kViewer},
      {"dotx", "TEST_DOCX_READING_DIR/basic.docx", FORMAT_XHTML, "DOCX", kMeta | kViewer},
      {"dotm", "TEST_DOCX_READING_DIR/basic.docx", FORMAT_XHTML, "DOCX", kMeta | kViewer},
      // ODT carries meta.xml, but nothing reads it: title and author stay empty.
      {"odt", "TEST_ODT_READING_DIR/basic.odt", FORMAT_XHTML, "ODT", 0},
      {"txt", "books/basic.txt", FORMAT_XHTML, "TXT", 0},
      {"md", "books/basic.md", FORMAT_XHTML, "MD", 0},
      {"markdown", "books/basic.md", FORMAT_XHTML, "MD", 0},
      {"rtf", "books/basic.rtf", FORMAT_XHTML, "RTF", 0},
      {"pdf", "books/basic.txt", FORMAT_PDF, "PDF", kMeta | kIdleIndex | kCover | kFixed},
      {"xps", "books/basic.txt", FORMAT_PDF, "XPS", kMeta | kIdleIndex | kCover | kFixed},
      {"oxps", "books/basic.txt", FORMAT_PDF, "XPS", kMeta | kIdleIndex | kCover | kFixed},
      {"cbz", "TEST_CBZ_READING_DIR/first.cbz", FORMAT_CBZ, "CBZ", kMeta | kCover | kFixed},
      // DjVu shares the CBZ viewer and covers, but has no metadata reader.
      {"djvu", "TEST_DJVU_READING_DIR/color.djvu", FORMAT_CBZ, "DjVu", kCover | kFixed},
      {"djv", "TEST_DJVU_READING_DIR/color.djvu", FORMAT_CBZ, "DjVu", kCover | kFixed},
  };

  char cwd[4096];
  test::ExpectTrue("current directory", getcwd(cwd, sizeof(cwd)) != nullptr);
  const std::string root = std::string(getenv("TEST_CBZ_READING_DIR")) + "/format-lists";
  mkdir(root.c_str(), 0777);
  test::ExpectEq("enter the scratch card", chdir(root.c_str()), 0);
  for (const char *dir : {"sdmc:", "sdmc:/3ds", "sdmc:/3ds/3dslibris",
                          "sdmc:/3ds/3dslibris/cache", "lower", "upper"})
    mkdir(dir, 0777);

  Text text;
  text.display.width = 240;
  text.display.height = 400;
  BookContext ctx;
  ctx.text = &text;
  const warmup_probe::App app;
  for (const FormatCase &c : cases) {
    for (int upper = 0; upper < 2; ++upper) {
      const std::string name =
          upper ? UpperAscii("book." + std::string(c.ext)) : "book." + std::string(c.ext);
      const std::string folder = root + (upper ? "/upper" : "/lower");
      const std::string path = folder + "/" + name;
      const std::string bytes = ReadFileBytes(SamplePath(c.sample));
      test::ExpectTrue((name + ": sample").c_str(), !bytes.empty());
      WriteFileBytes(path, bytes);
      auto expect = [&](const char *what, bool actual, bool wanted) {
        test::ExpectEq((name + ": " + what).c_str(), actual, wanted);
      };

      expect("the library lists it",
             app_flow_utils::ShouldIndexBookFilename(name.c_str()), true);
      expect("a hidden file is not listed",
             app_flow_utils::ShouldIndexBookFilename(("." + name).c_str()), false);
      const format_t format = app_flow_utils::DetectBookFormat(name.c_str());
      test::ExpectEq((name + ": format").c_str(), (int)format, (int)c.format);
      test::ExpectStrEq((name + ": label").c_str(), BookFormatLabel(name.c_str()), c.label);

      // Metadata: the predicate, the reader and the background job.
      expect("metadata predicate",
             library_metadata::CanReadCachedMetadata(name.c_str()), c.traits & kMeta);
      library_metadata::Value value;
      const auto status = library_metadata::Prepare(path, &value);
      // The XPS sample is not a package, and this build has no MuPDF, so its
      // PDF reader answers Unsupported (test_library_metadata_mupdf has it).
      library_metadata::Status wanted = library_metadata::Status::Ready;
      if (!(c.traits & kMeta) || std::string(c.ext) == "pdf")
        wanted = library_metadata::Status::Unsupported;
      else if (format == FORMAT_PDF)
        wanted = library_metadata::Status::Error;
      test::ExpectEq((name + ": metadata reader").c_str(), (int)status, (int)wanted);
      expect("background metadata",
             app_flow_utils::SupportsMetadataIndexing(format), c.traits & kIdleIndex);

      Book book(ctx);
      book.SetFolderName(folder.c_str());
      book.SetFileName(name.c_str());
      book.format = format;

      // Covers: every book gets a background job (for a picture beside it);
      // only some formats have an extractor.
      expect("cover job", warmup_probe::SupportsBrowserCoverWarmup(app, format, name.c_str()), true);
      book.metadataIndexTried = true;
      book.coverImagePath = "cover.png";
      const library_cover::Result cover = library_cover::Prepare(&book, path, true, false, true);
      test::ExpectEq((name + ": cover extractor").c_str(), (int)cover.status,
                     (int)(c.traits & kCover ? library_cover::Status::NeedsPreparation
                                             : library_cover::Status::Unsupported));
      book.coverImagePath.clear();

      // Opening, and what the open book then answers.
      const std::string cache = root + "/sdmc:/3ds/3dslibris/cache";
      EmptyCache(cache);
      g_stub_pdf_parse_path.clear();
      const uint8_t opened = book_parser::Open(&book);
      if (format == FORMAT_PDF) {
        // MuPDF's parser is a stub here: reaching it is the check.
        test::ExpectStrEq((name + ": reaches the MuPDF parser").c_str(),
                          g_stub_pdf_parse_path.c_str(), path.c_str());
      } else {
        test::ExpectEq((name + ": opens").c_str(), (int)opened, 0);
        expect("has pages", book.GetPageCount() > 0, true);
      }
      expect("fixed layout", book.IsFixedLayout(), c.traits & kFixed);
      expect("text settings", book.UsesTextLayoutSettings(), !(c.traits & kFixed));
      expect("MOBI settings", book.IsMobiFile(), std::string(c.label) == "MOBI");
      expect("image viewer",
             image_view::SupportsViewer(name.c_str(), book.IsMobiFile()), c.traits & kViewer);
      expect("page cache", EmptyCache(cache) > 0, c.traits & kPageCache);
      book.Close();
      remove(path.c_str());
    }
  }

  // Nothing else is listed, and none of it gets a label, metadata or viewer.
  for (const char *ext : {"cbr", "doc", "dot", "zip", "html", "xhtml", "htm",
                          "xml", "azw4", "epub.bak", "fb2.gz", "jpg"}) {
    const std::string name = "book." + std::string(ext);
    for (const std::string &n : {name, UpperAscii(name)}) {
      test::ExpectTrue((n + ": not listed").c_str(),
                       !app_flow_utils::ShouldIndexBookFilename(n.c_str()));
      test::ExpectStrEq((n + ": no label").c_str(), BookFormatLabel(n.c_str()), "Unknown");
      test::ExpectTrue((n + ": no metadata").c_str(),
                       !library_metadata::CanReadCachedMetadata(n.c_str()));
      test::ExpectTrue((n + ": no viewer").c_str(),
                       !image_view::SupportsViewer(n.c_str(), false));
    }
    // The parser does not check: anything it has no entry for goes to the XML
    // reader. Only files the library listed ever get here.
    WriteFileBytes(root + "/lower/" + name,
                   "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body><p>text</p></body></html>");
    Book book(ctx);
    book.SetFolderName((root + "/lower").c_str());
    book.SetFileName(name.c_str());
    test::ExpectEq((name + ": XML fallback").c_str(), (int)book_parser::Open(&book), 0);
    book.Close();
  }
  test::ExpectEq("leave the scratch card", chdir(cwd), 0);
}

} // namespace
