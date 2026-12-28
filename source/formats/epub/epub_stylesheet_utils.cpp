#include "formats/epub/epub_stylesheet_utils.h"

#include "expat.h"
#include "formats/common/xml_parse_utils.h"
#include "formats/common/html_entity_utils.h"
#include "shared/string_utils.h"
#include <string.h>

namespace epub_stylesheet_utils {
namespace {

struct HeadState {
  XML_Parser parser;
  std::vector<Stylesheet> sheets;
  std::string css;
  bool in_head = false;
  bool in_style = false;
  bool complete = false;
};

std::string LocalName(const char *name) {
  const char *colon = strrchr(name, ':');
  return ToLowerAscii(colon ? colon + 1 : name);
}

std::string Attribute(const char **attrs, const char *name) {
  for (int i = 0; attrs && attrs[i]; i += 2) {
    if (LocalName(attrs[i]) == name)
      return attrs[i + 1];
  }
  return std::string();
}

void XMLCALL Start(void *user, const char *name, const char **attrs) {
  HeadState &state = *static_cast<HeadState *>(user);
  const std::string tag = LocalName(name);
  if (tag == "head")
    state.in_head = true;
  if (!state.in_head)
    return;
  const std::string type = ToLowerAscii(Trim(Attribute(attrs, "type")));
  const bool is_css = type.empty() || type == "text/css";
  if (tag == "style" && is_css) {
    state.in_style = true;
    state.css.clear();
  } else if (tag == "link" && is_css &&
             ToLowerAscii(Trim(Attribute(attrs, "rel"))) == "stylesheet") {
    Stylesheet sheet;
    sheet.href = Attribute(attrs, "href");
    if (!sheet.href.empty())
      state.sheets.push_back(sheet);
  }
}

void XMLCALL End(void *user, const char *name) {
  HeadState &state = *static_cast<HeadState *>(user);
  const std::string tag = LocalName(name);
  if (tag == "style" && state.in_style) {
    Stylesheet sheet;
    sheet.css.swap(state.css);
    state.sheets.push_back(sheet);
    state.in_style = false;
  }
  if (tag == "head") {
    state.complete = true;
    state.in_head = false;
    XML_StopParser(state.parser, XML_FALSE);
  }
}

void XMLCALL Text(void *user, const char *text, int len) {
  HeadState &state = *static_cast<HeadState *>(user);
  if (state.in_style)
    state.css.append(text, (size_t)len);
}

} // namespace

std::vector<Stylesheet> ExtractHeadStylesheets(const std::string &xhtml,
                                             bool *head_complete) {
  if (head_complete)
    *head_complete = false;
  HeadState state;
  state.parser = XML_ParserCreate(NULL);
  if (!state.parser)
    return state.sheets;
  xml_parse_utils::SeedHashSalt(state.parser);
  XML_SetUserData(state.parser, &state);
  XML_SetElementHandler(state.parser, Start, End);
  XML_SetCharacterDataHandler(state.parser, Text);
  // A bounded prefix may end mid-element. Keep only completed stylesheets.
  const std::string normalized =
      html_entity_utils::NormalizeHtmlNamedEntitiesForXml(xhtml);
  XML_Parse(state.parser, normalized.data(), (int)normalized.size(), XML_FALSE);
  XML_ParserFree(state.parser);
  if (head_complete)
    *head_complete = state.complete;
  return state.sheets;
}

void MergeRules(const epub_css_class_map::CssClassMap &source,
                epub_css_class_map::CssClassMap *destination) {
  if (!destination)
    return;
  for (const auto &entry : source)
    epub_css_class_map::ApplyRule(entry.second, &(*destination)[entry.first]);
}

} // namespace epub_stylesheet_utils
