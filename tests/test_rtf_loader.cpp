#include "formats/common/text_helpers.h"
#include "formats/rtf/rtf_loader.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

[[noreturn]] void Fail(const std::string &message) {
  fprintf(stderr, "%s\n", message.c_str());
  std::exit(1);
}

void ExpectTrue(const char *label, bool value) {
  if (!value)
    Fail(std::string(label) + ": expected true");
}

void ExpectFalse(const char *label, bool value) {
  if (value)
    Fail(std::string(label) + ": expected false");
}

void ExpectEq(const char *label, const std::string &actual,
              const std::string &expected) {
  if (actual != expected)
    Fail(std::string(label) + ": expected [" + expected + "], got [" + actual +
         "]");
}

std::string RtfPath(const char *name) {
  const char *tmp = getenv("TMPDIR");
  return std::string(tmp && *tmp ? tmp : "/tmp") + "/" + name;
}

void TestBasicRtf() {
  std::string path = RtfPath("test_rtf_basic.rtf");
  FILE *f = fopen(path.c_str(), "wb");
  if (!f)
    Fail("cannot create temp file");
  fprintf(f, "{\\rtf1\\ansi Hello World}");
  fclose(f);

  std::string out;
  ExpectTrue("basic rtf", rtf_loader::ReadAndDecode(path.c_str(), &out));
  ExpectEq("basic content", out, "Hello World");
}

void TestRtfWithNewlines() {
  std::string path = RtfPath("test_rtf_newlines.rtf");
  FILE *f = fopen(path.c_str(), "wb");
  if (!f)
    Fail("cannot create temp file");
  fprintf(f, "{\\rtf1\\ansi Line1\\par Line2}");
  fclose(f);

  std::string out;
  ExpectTrue("rtf newlines", rtf_loader::ReadAndDecode(path.c_str(), &out));
  ExpectEq("normalized newlines", out, "Line1\nLine2");
}

void TestRtfWithUnicode() {
  std::string path = RtfPath("test_rtf_unicode.rtf");
  FILE *f = fopen(path.c_str(), "wb");
  if (!f)
    Fail("cannot create temp file");
  fprintf(f, "{\\rtf1\\ansi Caf\\'e9}");
  fclose(f);

  std::string out;
  ExpectTrue("rtf unicode", rtf_loader::ReadAndDecode(path.c_str(), &out));
  ExpectEq("unicode decoded", out, "Caf\xc3\xa9");
}

void TestRtfWithParagraph() {
  std::string path = RtfPath("test_rtf_par.rtf");
  FILE *f = fopen(path.c_str(), "wb");
  if (!f)
    Fail("cannot create temp file");
  fprintf(f, "{\\rtf1\\ansi First\\par\\par Second}");
  fclose(f);

  std::string out;
  ExpectTrue("rtf paragraph", rtf_loader::ReadAndDecode(path.c_str(), &out));
  ExpectEq("paragraph spacing", out, "First\n\nSecond");
}

void TestEmptyFile() {
  std::string path = RtfPath("test_rtf_empty.rtf");
  FILE *f = fopen(path.c_str(), "wb");
  if (!f)
    Fail("cannot create temp file");
  fclose(f);

  std::string out;
  ExpectFalse("empty file", rtf_loader::ReadAndDecode(path.c_str(), &out));
}

void TestNonexistentFile() {
  std::string out;
  ExpectFalse("nonexistent", rtf_loader::ReadAndDecode("/tmp/nonexistent_xyz.rtf", &out));
}

void TestRtfOnlyControlWords() {
  std::string path = RtfPath("test_rtf_controls.rtf");
  FILE *f = fopen(path.c_str(), "wb");
  if (!f)
    Fail("cannot create temp file");
  fprintf(f, "{\\rtf1\\ansi}");
  fclose(f);

  std::string out;
  ExpectTrue("rtf empty body", rtf_loader::ReadAndDecode(path.c_str(), &out));
  ExpectEq("empty rtf body", out, "");
}

void TestControlWordsEmitRealText() {
  const std::string path = RtfPath("test_rtf_replacements.rtf");
  FILE *f = fopen(path.c_str(), "wb");
  if (!f)
    Fail("cannot create RTF replacement fixture");
  fputs("{\\rtf1\\ansi A\\par B\\line C\\tab D"
        "\\emdash \\endash \\bullet \\lquote \\rquote "
        "\\ldblquote \\rdblquote \\bogus123 \\unknown123 \\ul E"
        "\\u233?F\\u-255?G}", f);
  fclose(f);
  std::string out;
  ExpectTrue("real RTF controls decode", rtf_loader::ReadAndDecode(path.c_str(), &out));
  ExpectEq("controls emit newlines tabs and UTF8, unknown word preserves body", out,
           "A\nB\nC\tD\xe2\x80\x94\xe2\x80\x93\xe2\x80\xa2"
           "\xe2\x80\x98\xe2\x80\x99\xe2\x80\x9c\xe2\x80\x9d" "E"
           "\xc3\xa9" "F\xef\xbc\x81" "G");
  remove(path.c_str());
}

void TestUnicodeFallbackCounts() {
  const std::string n = "Espa\xc3\xb1ol";
  ExpectEq("uc0 keeps the next char", DecodeRtfToUtf8("{\\rtf1\\uc0 Espa\\u241ol}"), n);
  ExpectEq("uc1 skips hex fallback", DecodeRtfToUtf8("{\\rtf1\\uc1 Espa\\u241\\'f1ol}"), n);
  ExpectEq("default uc skips ordinary fallback", DecodeRtfToUtf8("{\\rtf1 Espa\\u241?ol}"), n);
  ExpectEq("delimiter space is not a fallback", DecodeRtfToUtf8("{\\rtf1 Espa\\u241 ?ol}"), n);
  ExpectEq("uc2 skips two units", DecodeRtfToUtf8("{\\rtf1\\uc2 Espa\\u241\\'f1\\'f1ol}"), n);
  ExpectEq("uc2 skips two plain chars", DecodeRtfToUtf8("{\\rtf1\\uc2 Espa\\u241??ol}"), n);
  ExpectEq("uc is group scoped", DecodeRtfToUtf8("{\\rtf1{\\uc0 a\\u241b}c\\u241?d}"),
           "a\xc3\xb1" "bc\xc3\xb1" "d");
  ExpectEq("uc inherited by nested group", DecodeRtfToUtf8("{\\rtf1\\uc0{a\\u241b}}"),
           "a\xc3\xb1" "b");
}

void TestDestinationGroupsSkipped() {
  ExpectEq("fonttbl skipped", DecodeRtfToUtf8("{\\rtf1{\\fonttbl{\\f0 Arial;}}\\f0 Hola}"), "Hola");
  ExpectEq("colortbl skipped", DecodeRtfToUtf8("{\\rtf1{\\colortbl;\\red0\\green0\\blue0;}Hola}"), "Hola");
  ExpectEq("stylesheet skipped", DecodeRtfToUtf8("{\\rtf1{\\stylesheet{\\s0 Normal;}}Hola}"), "Hola");
  ExpectEq("info skipped", DecodeRtfToUtf8("{\\rtf1{\\info{\\title Secret}}Hola}"), "Hola");
  ExpectEq("generator skipped", DecodeRtfToUtf8("{\\rtf1{\\*\\generator Word;}Hola}"), "Hola");
  ExpectEq("font change mid sentence still shows",
           DecodeRtfToUtf8("{\\rtf1 one {\\f1 bold} two}"), "one bold two");
  ExpectEq("header text is visible", DecodeRtfToUtf8("{\\rtf1{\\header Top}Body}"), "TopBody");
}

// Writers wrap the file wherever they like, even inside a word.
void TestRawNewlinesAreNotText() {
  ExpectEq("LF inside a word", DecodeRtfToUtf8("{\\rtf1 pala\nbra}"), "palabra");
  ExpectEq("CRLF inside a word", DecodeRtfToUtf8("{\\rtf1 pala\r\nbra}"), "palabra");
  ExpectEq("newline ends a control word", DecodeRtfToUtf8("{\\rtf1\\ansi\r\nA\\par\r\nB}\r\n"), "A\nB");
  ExpectEq("newline is not the \\u fallback",
           DecodeRtfToUtf8("{\\rtf1 Espa\\u241\r\n?ol}"), "Espa\xc3\xb1ol");
}

// TextEdit ends each paragraph with a backslash and the line break.
void TestEscapedNewlineIsParagraph() {
  ExpectEq("backslash LF", DecodeRtfToUtf8("{\\rtf1 One\\\nTwo}"), "One\nTwo");
  ExpectEq("backslash CR", DecodeRtfToUtf8("{\\rtf1 One\\\rTwo}"), "One\nTwo");
  ExpectEq("backslash CRLF", DecodeRtfToUtf8("{\\rtf1 One\\\r\nTwo}"), "One\nTwo");
  ExpectEq("two in a row", DecodeRtfToUtf8("{\\rtf1 One\\\n\\\nTwo}"), "One\n\nTwo");
  ExpectEq("skipped destination", DecodeRtfToUtf8("{\\rtf1{\\info x\\\ny}Body}"), "Body");
}

} // namespace

// A control byte would reach the page as a token, however RTF spells it.
void TestControlBytesAreDropped() {
  std::string path = RtfPath("test_rtf_control.rtf");
  FILE *f = fopen(path.c_str(), "wb");
  if (!f)
    Fail("cannot create temp file");
  fputs("{\\rtf1\\ansi a\x02\\'06\\u15?b\\tab c\\par d}", f);
  fclose(f);

  std::string out;
  ExpectTrue("control bytes", rtf_loader::ReadAndDecode(path.c_str(), &out));
  ExpectEq("control bytes dropped", out, "ab\tc\nd");
}

int main() {
  TestControlBytesAreDropped();
  TestEscapedNewlineIsParagraph();
  TestRawNewlinesAreNotText();
  TestBasicRtf();
  TestRtfWithNewlines();
  TestRtfWithUnicode();
  TestRtfWithParagraph();
  TestEmptyFile();
  TestNonexistentFile();
  TestRtfOnlyControlWords();
  TestControlWordsEmitRealText();
  TestUnicodeFallbackCounts();
  TestDestinationGroupsSkipped();
  return 0;
}
