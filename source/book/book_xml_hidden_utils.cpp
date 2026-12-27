#include "shared/string_utils.h"
#include "book/book_xml_hidden_utils.h"

#include <string.h>

namespace book_xml_hidden_utils {

namespace {

bool AttrTruthyNoCaseLocal(const char *value) {
  if (!value || !value[0])
    return true;
  return EqualsAsciiNoCase(value, "1") ||
         EqualsAsciiNoCase(value, "true") ||
         EqualsAsciiNoCase(value, "yes") ||
         EqualsAsciiNoCase(value, "hidden");
}

bool HasTokenNoCase(const char *value, const char *token) {
  if (!value || !token || !token[0])
    return false;
  const size_t token_len = strlen(token);
  const char *p = value;
  while (*p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
      p++;
    if (!*p)
      break;
    const char *start = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
      p++;
    const size_t len = (size_t)(p - start);
    if (len == token_len) {
      bool match = true;
      for (size_t i = 0; i < len; i++) {
        unsigned char ca = (unsigned char)start[i];
        unsigned char cb = (unsigned char)token[i];
        if (ca >= 'A' && ca <= 'Z')
          ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z')
          cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) {
          match = false;
          break;
        }
      }
      if (match)
        return true;
    }
  }
  return false;
}

} // namespace

bool IsCosmeticPageBreakElement(const char **attr) {
  if (!attr)
    return false;

  bool aria_hidden = false;
  bool semantic_pagebreak = false;
  for (int i = 0; attr[i]; i += 2) {
    const char *name = attr[i];
    const char *value = attr[i + 1];
    if (XmlNameMatches(name, "aria-hidden")) {
      if (AttrTruthyNoCaseLocal(value))
        aria_hidden = true;
    } else if (XmlNameMatches(name, "type")) {
      if (HasTokenNoCase(value, "pagebreak"))
        semantic_pagebreak = true;
    } else if (XmlNameMatches(name, "role")) {
      if (HasTokenNoCase(value, "doc-pagebreak"))
        semantic_pagebreak = true;
    }
  }

  return aria_hidden && semantic_pagebreak;
}

} // namespace book_xml_hidden_utils
