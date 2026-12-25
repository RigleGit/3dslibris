#include "book/book_parser.h"
#include "formats/common/reflow_preparation.h"

#include "book/book.h"
#include "book/book_parse_deps.h"
#include "formats/cbz/cbz_parser.h"
#include "formats/docx/docx_parser.h"
#include "formats/djvu/djvu_parser.h"
#include "formats/common/book_error.h"
#include "formats/common/book_meta_cache.h"
#include "formats/common/library_metadata.h"
#include "formats/common/xml_book_parser.h"
#include "formats/epub/epub_parser.h"
#include "formats/fb2/fb2_parser.h"
#include "formats/markdown/markdown_parser.h"
#include "formats/mobi/mobi_parser.h"
#include "formats/odt/odt_parser.h"
#include "formats/pdf/pdf_parser.h"
#include "formats/rtf/rtf_parser.h"
#include "formats/txt/txt_parser.h"
#include "shared/debug_log.h"
#include "shared/string_utils.h"
#include "shared/open_cancel_poll.h"

#include <stdio.h>
#include <sys/param.h>
#include <sys/stat.h>
#include "shared/book_ext_utils.h"

namespace {

typedef bool (*BookParserCanParseFn)(Book *book, bool fulltext);
typedef uint8_t (*BookParserParseFn)(Book *book, const char *path,
                                     bool fulltext);

struct BookParserEntry {
  const char *name;
  BookParserCanParseFn can_parse;
  BookParserParseFn parse;
};

bool IsExt(Book *book, const char *ext) {
  return book && HasExtCI(book->GetFileName(), ext);
}

bool CanParseTxt(Book *book, bool fulltext) {
  return fulltext && IsExt(book, ".txt");
}

uint8_t ParseTxt(Book *book, const char *path, bool) {
  return txt_parser::Parse(book, path);
}

bool CanParseRtf(Book *book, bool fulltext) {
  return fulltext && IsExt(book, ".rtf");
}

uint8_t ParseRtf(Book *book, const char *path, bool) {
  return rtf_parser::Parse(book, path);
}

bool CanParseMarkdown(Book *book, bool fulltext) {
  return fulltext && (IsExt(book, ".md") || IsExt(book, ".markdown"));
}

uint8_t ParseMarkdown(Book *book, const char *path, bool) {
  return markdown_parser::Parse(book, path);
}

bool CanParseOdt(Book *book, bool fulltext) {
  return fulltext && IsExt(book, ".odt");
}

uint8_t ParseOdt(Book *book, const char *path, bool) {
  return odt_parser::Parse(book, path);
}

bool CanParseDocx(Book *book, bool fulltext) {
  return fulltext && book_ext_utils::IsDocx(book->GetFileName());
}

uint8_t ParseDocx(Book *book, const char *path, bool) {
  return docx_parser::Parse(book, path);
}

bool CanParseMobi(Book *book, bool fulltext) {
  return fulltext && book_ext_utils::IsMobiFamily(book->GetFileName());
}

uint8_t ParseMobi(Book *book, const char *path, bool) {
  return mobi_parser::Parse(book, path);
}

bool CanParsePdf(Book *book, bool fulltext) {
  return fulltext &&
         (IsExt(book, ".pdf") || IsExt(book, ".xps") ||
          IsExt(book, ".oxps"));
}

uint8_t ParsePdf(Book *book, const char *path, bool) {
  return pdf_parser::Parse(book, path);
}

bool CanParseCbz(Book *book, bool fulltext) {
  return fulltext && IsExt(book, ".cbz");
}

uint8_t ParseCbz(Book *book, const char *path, bool) {
  return cbz_parser::Parse(book, path);
}

bool CanParseDjvu(Book *book, bool fulltext) {
  return fulltext && book_ext_utils::IsDjvu(book->GetFileName());
}

uint8_t ParseDjvu(Book *book, const char *path, bool) {
  return djvu_parser::Parse(book, path);
}

bool CanParseFb2(Book *book, bool fulltext) {
  return fulltext && book_ext_utils::IsFb2Family(book->GetFileName());
}

uint8_t ParseFb2(Book *book, const char *path, bool fulltext) {
  const BookParseDeps deps = BuildBookParseDeps(book);
  return fb2_parser::Parse(book, path, fulltext, deps);
}

static const BookParserEntry kBookParsers[] = {
    {"txt", CanParseTxt, ParseTxt},
    {"rtf", CanParseRtf, ParseRtf},
    {"markdown", CanParseMarkdown, ParseMarkdown},
    {"odt", CanParseOdt, ParseOdt},
    {"docx", CanParseDocx, ParseDocx},
    {"mobi", CanParseMobi, ParseMobi},
    {"pdf", CanParsePdf, ParsePdf},
    {"cbz", CanParseCbz, ParseCbz},
    {"djvu", CanParseDjvu, ParseDjvu},
    {"fb2", CanParseFb2, ParseFb2},
};

std::string BuildPath(Book *book) {
  std::string path;
  if (!book)
    return path;
  path.append(book->GetFolderName());
  path.append("/");
  path.append(book->GetFileName());
  return path;
}

} // namespace

namespace book_parser {

uint8_t Open(Book *book) {
  if (!book)
    return 1;
  book->PrepareForOpen();
  return OpenPrepared(book);
}

uint8_t OpenPrepared(Book *book) {
  if (!book)
    return 1;
  if (open_cancel_poll::Poll(book, book->GetStatusReporter(),
                             "book-open-prepared"))
    return BOOK_ERR_CANCELLED;

  book->CaptureEbookImageSetting();
  const std::string path = BuildPath(book);
  char logmsg[256];
  snprintf(logmsg, sizeof(logmsg), "Opening: %s", path.c_str());
  DBG_LOG(book->GetStatusReporter(), logmsg);

  uint8_t err = 1;
  if (book_ext_utils::IsMobiFamily(book->GetFileName()) || book_ext_utils::IsFb2Family(book->GetFileName())) {
    ReflowPreparation preparation;
    if (!preparation.Begin(book, path)) return 1;
    ReflowPreparation::Result result;
    do { result=preparation.Step(); } while (result==ReflowPreparation::Pending);
    if (result!=ReflowPreparation::Complete) {preparation.Cancel();return 1;}
    err=0;
  } else if (book->format == FORMAT_EPUB) {
    DBG_LOGF(book->GetStatusReporter(),
             "BOOK parser enter: backend=epub-open file=%s",
             book->GetFileName() ? book->GetFileName() : "");
    err = epub_parser::Open(book, path);
    DBG_LOGF(book->GetStatusReporter(),
             "BOOK parser exit: backend=epub-open rc=%u pages=%u file=%s",
             (unsigned)err, (unsigned)book->GetPageCount(),
             book->GetFileName() ? book->GetFileName() : "");
  } else {
    err = Parse(book, true);
  }

  if (!err && book->GetPosition() > (int)book->GetPageCount())
    book->SetPosition((int)book->GetPageCount() - 1);
  return err;
}

uint8_t Parse(Book *book, bool fulltext) {
  if (!book)
    return 1;

  const std::string path_storage = BuildPath(book);
  const char *path = path_storage.c_str();

  for (size_t i = 0; i < sizeof(kBookParsers) / sizeof(kBookParsers[0]); i++) {
    const BookParserEntry &entry = kBookParsers[i];
    if (entry.can_parse(book, fulltext)) {
      DBG_LOGF(book->GetStatusReporter(),
               "BOOK parser enter: backend=%s file=%s",
               entry.name ? entry.name : "unknown",
               book->GetFileName() ? book->GetFileName() : "");
      const uint8_t err = entry.parse(book, path, fulltext);
      DBG_LOGF(book->GetStatusReporter(),
               "BOOK parser exit: backend=%s rc=%u pages=%u file=%s",
               entry.name ? entry.name : "unknown", (unsigned)err,
               (unsigned)book->GetPageCount(),
               book->GetFileName() ? book->GetFileName() : "");
      return err;
    }
  }

  const BookParseDeps deps = BuildBookParseDeps(book);
  DBG_LOGF(book->GetStatusReporter(),
           "BOOK parser enter: backend=xml-fallback file=%s",
           book->GetFileName() ? book->GetFileName() : "");
  const uint8_t err =
      xml_book_parser::ParseXmlBookFile(book, path, fulltext, deps,
                                        nullptr, nullptr);
  DBG_LOGF(book->GetStatusReporter(),
           "BOOK parser exit: backend=xml-fallback rc=%u pages=%u file=%s",
           (unsigned)err, (unsigned)book->GetPageCount(),
           book->GetFileName() ? book->GetFileName() : "");
  return err;
}

uint8_t IndexMetadata(Book *book, const char *path) {
  if (!book || !path) return BOOK_ERR_CORRUPT;
  library_metadata::Value value;
  const auto cancelled=[](void *context) {
    return static_cast<Book *>(context)->IsOpenAbortRequested();
  };
  const auto status=library_metadata::Prepare(path,&value,cancelled,book);
  if (status==library_metadata::Status::Cancelled) return BOOK_ERR_CANCELLED;
  if (status!=library_metadata::Status::Ready) return BOOK_ERR_CORRUPT;
  const auto &entry=value.entry;
  // The display may keep its filename fallback; only genuine fields were saved.
  if (!entry.title.empty()) book->SetTitle(entry.title.c_str());
  book->SetAuthor(entry.author);
  book->SetSeries(entry.series);
  book->SetLanguage(entry.language);
  book->SetPublisher(entry.publisher);
  book->SetPublished(entry.published);
  book->SetSubjects(entry.subjects);
  book->SetDescription(entry.description);
  book->coverImagePath=entry.cover_image_path;
  book->ClearBrowserDisplayNameCache();
  return 0;
}

uint8_t Index(Book *book) {
  if (!book)
    return 1;

  if (book->metadataIndexTried)
    return book->metadataIndexed ? 0 : 1;

  if (book->TryLoadMetadataFromCache())
    return 0;

  std::string path;
  path.append(book->GetFolderName());
  path.append("/");
  path.append(book->GetFileName());

  book->metadataIndexTried = true;
  int err = IndexMetadata(book, path.c_str());

  if (err == BOOK_ERR_CANCELLED) {
    book->metadataIndexTried = false;
    book->metadataIndexed    = false;
    return (uint8_t)err;
  }

  if (!err) {
    book->metadataIndexed = true;

  }

  return (uint8_t)err;
}

} // namespace book_parser
