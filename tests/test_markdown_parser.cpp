#include "formats/markdown/markdown_inline.h"

#include <cstdio>
#include <cstdlib>


namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

std::string Show(const std::string &s) {
  std::string r;
  for (size_t i = 0; i < s.size(); i++) {
    unsigned char c = (unsigned char)s[i];
    if (c < 32) {
      char buf[8];
      snprintf(buf, sizeof(buf), "<%d>", c);
      r += buf;
    } else {
      r.push_back((char)c);
    }
  }
  return r;
}

std::string Strip(const std::string &s) {
  std::string r;
  for (size_t i = 0; i < s.size(); i++)
    if ((unsigned char)s[i] >= 32 || s[i] == '\n')
      r.push_back(s[i]);
  return r;
}

std::string Tok(const std::string &s) {
  return markdown_parser::ConvertInlineMarkdown(s);
}

void ExpectEq(const char *label, const std::string &actual,
              const std::string &expected) {
  if (actual != expected)
    Fail(std::string(label) + ": expected [" + Show(expected) + "], got [" +
         Show(actual) + "]");
}

// The visible text must equal the input and no style token may be emitted.
void ExpectLiteral(const char *input) {
  std::string out = Tok(input);
  ExpectEq(input, out, input);
}

#define B1 "\x02"
#define B0 "\x03"
#define I1 "\x04"
#define I0 "\x05"
#define M1 "\x1a"
#define M0 "\x1b"

void TestLiteralCases() {
  ExpectLiteral("3*4=12");
  ExpectLiteral("3 * 4 = 12");
  ExpectLiteral("version_final_2");
  ExpectLiteral("a * lone star");
  ExpectLiteral("lone * star *");
  ExpectLiteral("snake_case_name and other_name");
  ExpectLiteral("**unclosed bold");
  ExpectLiteral("a `unclosed backtick");
}

void TestCodeIsLiteral() {
  ExpectEq("windows path", Tok("`C:\\Users\\Rodri`"),
           M1 "C:\\Users\\Rodri" M0);
  ExpectEq("regex", Tok("`\\d+`"), M1 "\\d+" M0);
  ExpectEq("stars in code", Tok("`a*b*` and `_x_`"),
           M1 "a*b*" M0 " and " M1 "_x_" M0);
}

void TestEscapes() {
  ExpectEq("escaped stars", Tok("\\*not italic\\*"), "*not italic*");
  ExpectEq("escaped backtick", Tok("\\`x\\`"), "`x`");
  ExpectEq("non punctuation keeps backslash", Tok("C:\\Users"), "C:\\Users");
  ExpectEq("escaped backslash", Tok("a\\\\b"), "a\\b");
}

void TestIntentionalStyles() {
  ExpectEq("italic star", Tok("*it*"), I1 "it" I0);
  ExpectEq("italic underscore", Tok("_it_"), I1 "it" I0);
  ExpectEq("bold star", Tok("**b**"), B1 "b" B0);
  ExpectEq("bold underscore", Tok("__b__"), B1 "b" B0);
  ExpectEq("bold italic", Tok("***bi***"), I1 B1 "bi" I0 B0 + std::string());
  ExpectEq("inside sentence", Tok("a *it* and **b** end"),
           "a " I1 "it" I0 " and " B1 "b" B0 " end");
  ExpectEq("text preserved", Strip(Tok("x *it* _y_ **z**")), "x it y z");
  ExpectEq("intraword star styles", Tok("un*frigging*believable"),
           "un" I1 "frigging" I0 "believable");
}

} // namespace

int main() {
  TestLiteralCases();
  TestCodeIsLiteral();
  TestEscapes();
  TestIntentionalStyles();
  return 0;
}
