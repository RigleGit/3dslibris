#include "formats/common/xml_book_parser.h"

#include "book/book.h"
#include "book/book_xml.h"
#include "formats/common/plain_text_perf_utils.h"
#include "formats/common/book_error.h"
#include "formats/common/xml_parse_utils.h"
#include "formats/fb2/fb2_source.h"
#include "parse.h"
#include "shared/open_cancel_poll.h"
#include "shared/parser_limits.h"
#include "shared/string_utils.h"

#include <stdio.h>
#include <memory>
#include <new>
#include "shared/book_ext_utils.h"

namespace xml_book_parser {
namespace {

using plain_text_perf_utils::CapturePlainTextPerfBaseline;
using plain_text_perf_utils::FillPlainTextStreamPerf;
using plain_text_perf_utils::LogPlainTextStreamPerf;
using plain_text_perf_utils::PlainTextPerfBaseline;
using plain_text_perf_utils::PlainTextStreamPerf;

static void InitParsedataWithDeps(parsedata_t *parsedata, Book *book,
                                  const BookParseDeps &deps) {
  if (!parsedata)
    return;
  parse_init(parsedata);
  parsedata->reporter = deps.reporter;
  parsedata->ts = deps.ts;
  if (deps.ts) {
    // Style markers may precede the first glyph; do not rely on an empty
    // page buffer to initialize the same baseline used by Page::Draw.
    parsedata->pen.x = deps.ts->margin.left;
    parsedata->pen.y = deps.ts->margin.top + deps.ts->GetHeight();
  }
  parsedata->prefs = deps.prefs;
  parsedata->book = book;
}

} // namespace

u8 ParseXmlBookFile(Book *book, const char *path, bool fulltext,
                    const BookParseDeps &deps,
                    BuildFb2FallbackChaptersFn build_fb2_fallback,
                    SetTocConfidenceFn set_toc_confidence) {
  if (!book || !path)
    return 255;
  // A zipped FB2 (.fbz, .fb2.zip) streams its entry through the same reader.
  fb2_source::Reader source;
  if (!source.Open(path))
    return 255;

  u8 rc = 0;
  std::unique_ptr<parsedata_t> parsedata_owner(new (std::nothrow) parsedata_t);
  if (!parsedata_owner)
    return XML_ERROR_NO_MEMORY;
  parsedata_t &parsedata = *parsedata_owner;
  InitParsedataWithDeps(&parsedata, book, deps);
  parsedata.fb2_mode = fulltext && book_ext_utils::IsFb2Family(book->GetFileName());
#ifdef DSLIBRIS_DEBUG
  const u64 xml_parse_begin = osGetTime();
  const u16 xml_pages_before = book->GetPageCount();
#endif
  PlainTextPerfBaseline xml_perf_baseline;
  CapturePlainTextPerfBaseline(parsedata, &xml_perf_baseline);

  xml_parse_utils::XmlParserOptions options;
  options.user_data = &parsedata;
  options.abort_parse = [](void *user_data) {
    parsedata_t *parsedata = static_cast<parsedata_t *>(user_data);
    return parsedata &&
           ((parsedata->book &&
             open_cancel_poll::Poll(parsedata->book, parsedata->reporter,
                                    "xml-book-stream")) ||
            (parsedata->book && parsedata->book->IsOpenAbortRequested()) ||
            (parsedata->reporter && parsedata->reporter->ShouldAbortWork()));
  };
  options.abort_user_data = &parsedata;
  options.default_handler = xml::book::fallback;
  options.processing_instruction = xml::book::instruction;
  options.start_element = xml::book::start;
  options.end_element = xml::book::end;
  options.character_data = xml::book::chardata;
  if (!fulltext) {
    options.start_element = xml::book::metadata::start;
    options.end_element = xml::book::metadata::end;
    options.character_data = xml::book::metadata::chardata;
  }
  xml_parse_utils::XmlParseResult parse_result =
      xml_parse_utils::ParseXmlReadStream(
          fb2_source::ReadCallback, &source, options,
          parser_limits::kXmlStreamBufferSize,
          [](void *user_data) {
            parsedata_t *parsedata = static_cast<parsedata_t *>(user_data);
            return parsedata && parsedata->status;
          });
  source.Close();
  if (!parse_result.ok) {
    if (parse_result.error_code == XML_ERROR_ABORTED) {
      rc = BOOK_ERR_CANCELLED;
    } else {
      if (deps.reporter)
        deps.reporter->PrintStatus(
            xml_parse_utils::FormatXmlParseError(parse_result).c_str());
      rc = 254;
    }
  }

  if (rc == 0 && fulltext && parsedata.fb2_mode) {
    bool has_structured_toc = !book->GetChapters().empty();
    if (!has_structured_toc && build_fb2_fallback)
      build_fb2_fallback(book);
    if (!book->GetChapters().empty()) {
      if (set_toc_confidence)
        set_toc_confidence(book, has_structured_toc);
    } else {
      book->ClearTocConfidence();
    }
  }

#ifdef DSLIBRIS_DEBUG
  if (deps.reporter && fulltext) {
    PlainTextStreamPerf perf;
    FillPlainTextStreamPerf(parsedata, xml_perf_baseline,
                            osGetTime() - xml_parse_begin, 0,
                            book->GetPageCount() - xml_pages_before, &perf);
    LogPlainTextStreamPerf(
        deps.reporter, parsedata.fb2_mode ? "FB2 layout" : "XML layout", perf,
        rc == 0);
  }
#endif

  return rc;
}

} // namespace xml_book_parser
