/*
    3dslibris - mobi_toc_resolver.h

    MOBI TOC resolver helpers (inline filepos fallback).
*/

#pragma once

#include <string>
#include <vector>

#include <3ds/types.h>

#include "formats/mobi/mobi_structured_toc_parser.h"

class IStatusReporter;

namespace mobi_toc_resolver {

struct InlineTitleCallbacks {
  bool (*looks_like_structured_title)(const std::string &title);
  std::string (*fold_latin_for_match)(const std::string &text);
  size_t (*count_ascii_words)(const std::string &text);
  bool (*is_mostly_digits_or_punctuation)(const std::string &text);
};

struct PrepareCallbacks {
  mobi_structured_toc_parser::ParseCallbacks structured;
  InlineTitleCallbacks inline_title;
};

bool ParseInlineFileposToc(const std::string &markup_utf8, u32 text_len,
                           const InlineTitleCallbacks &callbacks,
                           std::vector<mobi_structured_toc_parser::MobiStructuredTocEntry> *out,
                           IStatusReporter *reporter);

bool PrepareStructuredToc(
    const std::string &raw, const std::vector<u32> &offsets, u32 ncx_index,
    u32 encoding, const std::string *markup_utf8, u32 text_len,
    const PrepareCallbacks &callbacks,
    std::vector<mobi_structured_toc_parser::MobiStructuredTocEntry> *out,
    bool *structured_from_filepos, IStatusReporter *reporter,
    const mobi_structured_toc_parser::PositionResolver *kf8_resolver = NULL);

} // namespace mobi_toc_resolver

