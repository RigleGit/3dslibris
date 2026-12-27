#include "formats/common/text_helpers.h"
#include "test_assert.h"

#include <string>

namespace {

void TestNormalizeNewlinesNoOpWithoutCarriageReturns() {
  std::string text = "line one\nline two\nline three";
  NormalizeNewlines(&text);
  test::ExpectStrEq("newline no-op", text.c_str(),
                    "line one\nline two\nline three");
}

void TestNormalizeNewlinesCollapsesCrLfAndCr() {
  std::string text = "a\r\nb\rc";
  NormalizeNewlines(&text);
  test::ExpectStrEq("newline normalize", text.c_str(), "a\nb\nc");
}

const std::string kSpanish = "Ma\xc3\xb1" "ana, caf\xc3\xa9, canci\xc3\xb3n, "
                             "ni\xc3\xb1o, \xc3\xa1rbol, adi\xc3\xb3s. ";

void TestOneBadByteKeepsUtf8Accents() {
  test::ExpectStrEq("one bad byte",
                    NormalizeTextUtf8(kSpanish + "x\xf1y " + kSpanish).c_str(),
                    (kSpanish + "x\xc3\xb1y " + kSpanish).c_str());
}

void TestUtf8CutInLastCharacter() {
  // An em dash that lost its last byte.
  test::ExpectStrEq("cut tail",
                    NormalizeTextUtf8(kSpanish + kSpanish + "\xe2\x80").c_str(),
                    (kSpanish + kSpanish + "\xc3\xa2\xe2\x82\xac").c_str());
}

void TestCp1252SpanishText() {
  test::ExpectStrEq(
      "cp1252",
      NormalizeTextUtf8("\x93" "Ma\xf1" "ana\x94, dijo. \xabS\xcd\xbb, \xbfqu\xe9?")
          .c_str(),
      "\xe2\x80\x9c" "Ma\xc3\xb1" "ana\xe2\x80\x9d, dijo. \xc2\xab" "S\xc3\x8d"
      "\xc2\xbb, \xc2\xbfqu\xc3\xa9?");
}

void TestPlainAscii() {
  test::ExpectStrEq("ascii", NormalizeTextUtf8("plain text\n").c_str(),
                    "plain text\n");
}

void TestShortCp1252SingleAccent() {
  test::ExpectStrEq("single accent", NormalizeTextUtf8("caf\xe9").c_str(),
                    "caf\xc3\xa9");
}

} // namespace

int main() {
  TestUtf8CutInLastCharacter();
  TestOneBadByteKeepsUtf8Accents();
  TestCp1252SpanishText();
  TestPlainAscii();
  TestShortCp1252SingleAccent();
  TestNormalizeNewlinesNoOpWithoutCarriageReturns();
  TestNormalizeNewlinesCollapsesCrLfAndCr();
  return 0;
}
