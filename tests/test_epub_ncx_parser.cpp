#include "formats/epub/epub_ncx_parser.h"
#include "formats/epub/epub_limits.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

static int g_pass = 0;
static int g_fail = 0;

[[noreturn]] void Fail(const char *label, const char *reason) {
  fprintf(stderr, "FAIL %s: %s\n", label, reason);
  g_fail++;
  std::exit(1);
}

void ExpectTrue(const char *label, bool value) {
  if (!value)
    Fail(label, "expected true");
  g_pass++;
}

void ExpectFalse(const char *label, bool value) {
  if (value)
    Fail(label, "expected false");
  g_pass++;
}

void ExpectEq(const char *label, size_t actual, size_t expected) {
  if (actual != expected) {
    char buf[128];
    snprintf(buf, sizeof(buf), "expected %zu, got %zu", expected, actual);
    Fail(label, buf);
  }
  g_pass++;
}

void ExpectStrEq(const char *label, const std::string &actual,
                 const char *expected) {
  if (actual != expected) {
    char buf[256];
    snprintf(buf, sizeof(buf), "expected '%s', got '%s'", expected,
             actual.c_str());
    Fail(label, buf);
  }
  g_pass++;
}

// ---- NCX (EPUB2) tests ----

void TestParseNcxBasic() {
  const char *xml = "<?xml version='1.0'?>"
                    "<ncx><navMap>"
                    "<navPoint><navLabel><text>Chapter 1</text></navLabel>"
                    "<content src='chapter1.html'/></navPoint>"
                    "<navPoint><navLabel><text>Chapter 2</text></navLabel>"
                    "<content src='chapter2.html'/></navPoint>"
                    "</navMap></ncx>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNcxWithExpat(xml, "", &entries);
  ExpectTrue("ncx basic: ok", ok);
  ExpectEq("ncx basic: count", entries.size(), 2);
  ExpectStrEq("ncx basic: title[0]", entries[0].title, "Chapter 1");
  ExpectStrEq("ncx basic: href[0]", entries[0].href, "chapter1.html");
  ExpectStrEq("ncx basic: title[1]", entries[1].title, "Chapter 2");
}

void TestParseNcxWithBasePath() {
  const char *xml = "<?xml version='1.0'?>"
                    "<ncx><navMap>"
                    "<navPoint><navLabel><text>Intro</text></navLabel>"
                    "<content src='text/intro.html'/></navPoint>"
                    "</navMap></ncx>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNcxWithExpat(xml, "OEBPS/toc.ncx", &entries);
  ExpectTrue("ncx basepath: ok", ok);
  ExpectEq("ncx basepath: count", entries.size(), 1);
  ExpectStrEq("ncx basepath: href", entries[0].href, "OEBPS/text/intro.html");
}

void TestParseNcxNestedLevels() {
  const char *xml = "<?xml version='1.0'?>"
                    "<ncx><navMap>"
                    "<navPoint>"
                    "  <navLabel><text>Part I</text></navLabel>"
                    "  <content src='part1.html'/>"
                    "  <navPoint>"
                    "    <navLabel><text>Section 1.1</text></navLabel>"
                    "    <content src='sec1_1.html'/>"
                    "  </navPoint>"
                    "</navPoint>"
                    "</navMap></ncx>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNcxWithExpat(xml, "", &entries);
  ExpectTrue("ncx nested: ok", ok);
  ExpectEq("ncx nested: count", entries.size(), 2);
  ExpectStrEq("ncx nested: title[0]", entries[0].title, "Part I");
  ExpectStrEq("ncx nested: title[1]", entries[1].title, "Section 1.1");
  ExpectEq("ncx nested: level[0]", entries[0].level, 0);
  ExpectEq("ncx nested: level[1]", entries[1].level, 1);
}

static std::string Point(const char *title, const char *src,
                         const std::string &children = "") {
  std::string out = "<navPoint><navLabel><text>";
  out += title;
  out += "</text></navLabel><content src='";
  out += src;
  return out + "'/>" + children + "</navPoint>";
}

static void ExpectList(const char *label, const std::vector<toc_entry_t> &e,
                       const char *expected) {
  std::string got;
  for (const toc_entry_t &x : e)
    got += std::to_string((int)x.level) + " " + x.title + "=" + x.href + ";";
  ExpectStrEq(label, got, expected);
}

// The index reads as written: every entry before the ones it contains. A
// parent that cannot be an entry leaves its children where they were.
void TestNcxParentsComeFirst() {
  const std::string xml =
      "<ncx><navMap>" +
      Point("P1", "p1", Point("A", "a", Point("A1", "a1")) + Point("B", "b")) +
      Point("", "untitled", Point("C", "c")) +
      Point("NoHref", "", Point("D", "d")) + Point("P2", "p2") +
      "</navMap></ncx>";
  const char *expected = "0 P1=p1;1 A=a;2 A1=a1;1 B=b;1 C=c;1 D=d;0 P2=p2;";
  std::vector<toc_entry_t> entries;
  ExpectTrue("ncx order: ok",
             epub_ncx_parser::ParseNcxWithExpat(xml, "", &entries));
  ExpectList("ncx order", entries, expected);

  // A file cut short is read by the fallback, which must list it the same way.
  const std::string broken =
      "<ncx><docTitle><text>Book</text></docTitle>" +
      xml.substr(5, xml.size() - 5 - strlen("</navMap></ncx>"));
  entries.clear();
  ExpectFalse("ncx broken: expat rejects",
              epub_ncx_parser::ParseNcxWithExpat(broken, "", &entries));
  ExpectEq("ncx broken: nothing kept", entries.size(), 0);
  ExpectTrue("ncx broken: fallback ok",
             epub_ncx_parser::ParseNcxLightweight(broken, "", &entries));
  ExpectList("ncx fallback order", entries, expected);
}

// The limit keeps the first entries of the index, parents included.
void TestNcxLimitKeepsFirstEntries() {
  std::string children;
  for (size_t i = 0; i < epub_limits::kTocMaxEntries; ++i)
    children += Point("c", "c.html");
  std::vector<toc_entry_t> entries;
  ExpectTrue("ncx limit: ok",
             epub_ncx_parser::ParseNcxWithExpat(
                 "<ncx><navMap>" + Point("Part", "p.html", children) +
                     Point("Last", "last.html") + "</navMap></ncx>",
                 "", &entries));
  ExpectEq("ncx limit: count", entries.size(), epub_limits::kTocMaxEntries);
  ExpectStrEq("ncx limit: parent kept", entries[0].title, "Part");
  ExpectStrEq("ncx limit: tail dropped", entries.back().title, "c");
}

void TestParseNcxEmptyInput() {
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNcxWithExpat("", "", &entries);
  ExpectFalse("ncx empty: false", ok);
  ExpectEq("ncx empty: no entries", entries.size(), 0);
}

void TestParseNcxMalformed() {
  const char *xml = "<?xml version='1.0'?><ncx><navMap><navPoint>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNcxWithExpat(xml, "", &entries);
  ExpectFalse("ncx malformed: false", ok);
}

void TestParseNcxNullEntries() {
  const char *xml = "<?xml version='1.0'?><ncx><navMap>"
                    "<navPoint><navLabel><text>X</text></navLabel>"
                    "<content src='x.html'/></navPoint></navMap></ncx>";
  bool ok = epub_ncx_parser::ParseNcxWithExpat(xml, "", NULL);
  ExpectFalse("ncx null entries: false", ok);
}

void TestParseNcxWithFragmentHref() {
  const char *xml = "<?xml version='1.0'?>"
                    "<ncx><navMap>"
                    "<navPoint><navLabel><text>Anchor</text></navLabel>"
                    "<content src='chapter1.html#section2'/></navPoint>"
                    "</navMap></ncx>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNcxWithExpat(xml, "", &entries);
  ExpectTrue("ncx fragment: ok", ok);
  ExpectEq("ncx fragment: count", entries.size(), 1);
  ExpectStrEq("ncx fragment: href", entries[0].href, "chapter1.html#section2");
}

// ---- NCX lightweight fallback tests ----

void TestParseNcxLightweightBasic() {
  const char *xml = "<?xml version='1.0'?>"
                    "<ncx><navMap>"
                    "<navPoint><content src='ch1.html'/>"
                    "<navLabel><text>Chapter One</text></navLabel>"
                    "</navPoint>"
                    "</navMap></ncx>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNcxLightweight(xml, "", &entries);
  ExpectTrue("ncx lite: ok", ok);
  ExpectEq("ncx lite: count", entries.size(), 1);
  ExpectStrEq("ncx lite: title", entries[0].title, "Chapter One");
  ExpectStrEq("ncx lite: href", entries[0].href, "ch1.html");
}

void TestParseNcxLightweightEmpty() {
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNcxLightweight("", "", &entries);
  ExpectFalse("ncx lite empty: false", ok);
}

// ---- NAV (EPUB3) tests ----

void TestParseNavBasic() {
  const char *xml =
      "<?xml version='1.0'?>"
      "<html xmlns='http://www.w3.org/1999/xhtml'>"
      "<body>"
      "<nav epub:type='toc'>"
      "<ol>"
      "<li><a href='chapter1.html'>Chapter 1</a></li>"
      "<li><a href='chapter2.html'>Chapter 2</a></li>"
      "</ol>"
      "</nav>"
      "</body></html>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNavWithExpat(xml, "", &entries);
  ExpectTrue("nav basic: ok", ok);
  ExpectEq("nav basic: count", entries.size(), 2);
  ExpectStrEq("nav basic: title[0]", entries[0].title, "Chapter 1");
  ExpectStrEq("nav basic: href[0]", entries[0].href, "chapter1.html");
  ExpectStrEq("nav basic: title[1]", entries[1].title, "Chapter 2");
}

void TestParseNavWithBasePath() {
  const char *xml =
      "<?xml version='1.0'?>"
      "<html><body>"
      "<nav epub:type='toc'>"
      "<ol><li><a href='text/ch1.xhtml'>Ch 1</a></li></ol>"
      "</nav></body></html>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNavWithExpat(xml, "OEBPS/toc.xhtml", &entries);
  ExpectTrue("nav basepath: ok", ok);
  ExpectEq("nav basepath: count", entries.size(), 1);
  ExpectStrEq("nav basepath: href", entries[0].href, "OEBPS/text/ch1.xhtml");
}

void TestParseNavNestedLevels() {
  const char *xml =
      "<?xml version='1.0'?>"
      "<html><body>"
      "<nav epub:type='toc'><ol>"
      "<li><a href='part1.html'>Part I</a>"
      "  <ol>"
      "    <li><a href='ch1.html'>Chapter 1</a></li>"
      "  </ol>"
      "</li>"
      "</ol></nav></body></html>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNavWithExpat(xml, "", &entries);
  ExpectTrue("nav nested: ok", ok);
  ExpectEq("nav nested: count", entries.size(), 2);
  ExpectStrEq("nav nested: title[0]", entries[0].title, "Part I");
  ExpectStrEq("nav nested: title[1]", entries[1].title, "Chapter 1");
}

void TestParseNavEmpty() {
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNavWithExpat("", "", &entries);
  ExpectFalse("nav empty: false", ok);
  ExpectEq("nav empty: no entries", entries.size(), 0);
}

void TestParseNavMalformed() {
  const char *xml = "<?xml version='1.0'?><html><body><nav epub:type='toc'>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNavWithExpat(xml, "", &entries);
  ExpectFalse("nav malformed: false", ok);
}

void TestParseNavIgnoresNonTocNav() {
  const char *xml =
      "<?xml version='1.0'?>"
      "<html><body>"
      "<nav epub:type='landmarks'>"
      "<ol><li><a href='cover.html'>Cover</a></li></ol>"
      "</nav>"
      "<nav epub:type='toc'>"
      "<ol><li><a href='ch1.html'>Chapter 1</a></li></ol>"
      "</nav>"
      "</body></html>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNavWithExpat(xml, "", &entries);
  ExpectTrue("nav non-toc skipped: ok", ok);
  ExpectEq("nav non-toc skipped: only toc entries", entries.size(), 1);
  ExpectStrEq("nav non-toc skipped: href", entries[0].href, "ch1.html");
}

void TestParseNavWithFragment() {
  const char *xml =
      "<?xml version='1.0'?>"
      "<html><body>"
      "<nav epub:type='toc'>"
      "<ol><li><a href='ch1.html#intro'>Intro</a></li></ol>"
      "</nav></body></html>";
  std::vector<toc_entry_t> entries;
  bool ok = epub_ncx_parser::ParseNavWithExpat(xml, "", &entries);
  ExpectTrue("nav fragment: ok", ok);
  ExpectEq("nav fragment: count", entries.size(), 1);
  ExpectStrEq("nav fragment: href", entries[0].href, "ch1.html#intro");
}

// ---- Href resolution (NCX, lightweight NCX and NAV) ----

struct HrefCase {
  const char *ref;
  const char *expected;
};

void TestHrefResolution() {
  const char *base = "OEBPS/Misc/index.xhtml";
  const HrefCase cases[] = {
      {"ch.xhtml", "OEBPS/Misc/ch.xhtml"},
      {"sub/ch.xhtml", "OEBPS/Misc/sub/ch.xhtml"},
      {"./ch.xhtml", "OEBPS/Misc/ch.xhtml"},
      {"../Text/ch.xhtml#a", "OEBPS/Text/ch.xhtml#a"},
      {"../../ch.xhtml", "ch.xhtml"},
      {"../Text/My%20Ch.xhtml", "OEBPS/Text/My Ch.xhtml"},
      // Decoded once, like the manifest path of the same file.
      {"a%2520b.xhtml", "OEBPS/Misc/a%20b.xhtml"},
      // A fragment alone points inside the index document itself.
      {"#frag", "OEBPS/Misc/index.xhtml#frag"},
  };
  for (const HrefCase &c : cases) {
    const std::string ncx = std::string("<ncx><navMap><navPoint><navLabel>"
                                        "<text>T</text></navLabel><content src='") +
                            c.ref + "'/></navPoint></navMap></ncx>";
    const std::string lite = std::string("<ncx><content src='") + c.ref +
                             "'/><text>T</text></ncx>";
    const std::string nav =
        std::string("<html><body><nav epub:type='toc'><ol><li><a href='") +
        c.ref + "'>T</a></li></ol></nav></body></html>";
    std::vector<toc_entry_t> a, b, d;
    ExpectTrue("href ncx: ok",
               epub_ncx_parser::ParseNcxWithExpat(ncx, base, &a));
    ExpectStrEq("href ncx", a[0].href, c.expected);
    ExpectTrue("href lite: ok",
               epub_ncx_parser::ParseNcxLightweight(lite, base, &b));
    ExpectStrEq("href lite", b[0].href, c.expected);
    ExpectTrue("href nav: ok",
               epub_ncx_parser::ParseNavWithExpat(nav, base, &d));
    ExpectStrEq("href nav", d[0].href, c.expected);
  }
}

// A loose '&' or an HTML entity must not spoil the whole index.
void TestIndexSurvivesBadAmpersands() {
  const char *raw = "Tom & Jerry&nbsp;&amp; &bogus; &#233;&";
  const char *title = "Tom & Jerry\xc2\xa0& &bogus; \xc3\xa9&";
  const std::string ncx =
      std::string("<ncx><navMap><navPoint><navLabel><text>") + raw +
      "</text></navLabel><content src='a.xhtml?x=1&y=2'/>"
      "<navPoint><navLabel><text>Child</text></navLabel>"
      "<content src='b.xhtml'/></navPoint></navPoint></navMap></ncx>";
  const std::string nav =
      std::string("<html><body><nav epub:type='toc'><ol><li><a href='a.xhtml?x=1&y=2'>") +
      raw + "</a><ol><li><a href='b.xhtml'>Child</a></li></ol></li></ol></nav>"
            "</body></html>";
  for (int is_nav = 0; is_nav < 2; ++is_nav) {
    std::vector<toc_entry_t> e;
    const bool ok =
        is_nav ? epub_ncx_parser::ParseNavWithExpat(nav, "", &e)
               : epub_ncx_parser::ParseNcxWithExpat(ncx, "", &e);
    ExpectTrue(is_nav ? "amp nav: ok" : "amp ncx: ok", ok);
    ExpectEq("amp: count", e.size(), 2);
    ExpectStrEq("amp: title", e[0].title, title);
    ExpectStrEq("amp: href", e[0].href, "a.xhtml?x=1&y=2");
    ExpectEq("amp: child level", e[1].level, 1);
  }
}

} // namespace

int main() {
  TestIndexSurvivesBadAmpersands();
  TestHrefResolution();
  TestParseNcxBasic();
  TestParseNcxWithBasePath();
  TestParseNcxNestedLevels();
  TestNcxParentsComeFirst();
  TestNcxLimitKeepsFirstEntries();
  TestParseNcxEmptyInput();
  TestParseNcxMalformed();
  TestParseNcxNullEntries();
  TestParseNcxWithFragmentHref();
  TestParseNcxLightweightBasic();
  TestParseNcxLightweightEmpty();
  TestParseNavBasic();
  TestParseNavWithBasePath();
  TestParseNavNestedLevels();
  TestParseNavEmpty();
  TestParseNavMalformed();
  TestParseNavIgnoresNonTocNav();
  TestParseNavWithFragment();

  fprintf(stderr, "Results: %d/%d passed, %d failed\n", g_pass, g_pass + g_fail,
          g_fail);
  return g_fail > 0 ? 1 : 0;
}
