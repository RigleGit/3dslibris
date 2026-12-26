#pragma once

#include "book/book_parse_deps.h"
#include "formats/common/plain_text_stream.h"
#include "formats/mobi/mobi_toc_finalize.h"
#include "formats/mobi/mobi_toc_prepare.h"

#include <string>

namespace mobi_parser {

typedef mobi_toc_prepare::StructuredCallbacks (*MakeStructuredTocCallbacksFn)();
typedef mobi_toc_prepare::InlineTitleCallbacks (*MakeInlineTitleCallbacksFn)();
typedef mobi_toc_finalize::FinalizeCallbacks (*MakeFinalizeCallbacksFn)();
typedef plain_text_stream::ContinueCallbacks (*MakePlainContinueCallbacksFn)();

struct Hooks {
  MakeStructuredTocCallbacksFn make_structured_toc_callbacks;
  MakeInlineTitleCallbacksFn make_inline_title_callbacks;
  MakeFinalizeCallbacksFn make_finalize_callbacks;
  MakePlainContinueCallbacksFn make_plain_continue_callbacks;

  Hooks()
      : make_structured_toc_callbacks(NULL), make_inline_title_callbacks(NULL),
        make_finalize_callbacks(NULL), make_plain_continue_callbacks(NULL) {}
};

u8 ParseFile(Book *book, const char *path, const Hooks &hooks);
u8 Parse(Book *book, const char *path);
int ExtractCover(Book *book, const std::string &path);

} // namespace mobi_parser
