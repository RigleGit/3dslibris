#pragma once

#include <string>

namespace markdown_parser {

// Converts inline Markdown (emphasis, code spans, escapes, links) into text
// carrying TEXT_* style tokens. Markers without a matching closer stay literal.
std::string ConvertInlineMarkdown(const std::string &in);

} // namespace markdown_parser
