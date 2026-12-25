#include "formats/docx/docx_numbering.h"

#include <stdio.h>
#include <string>

#include "test_assert.h"

using docx_numbering::Numbering;

static bool Parse(Numbering *n, const std::string &xml) {
  XML_Parser p = XML_ParserCreate(NULL);
  XML_SetUserData(p, n);
  XML_SetElementHandler(p, Numbering::StartElement, Numbering::EndElement);
  const bool ok = XML_Parse(p, xml.data(), (int)xml.size(), 1) != XML_STATUS_ERROR;
  XML_ParserFree(p);
  return ok;
}

static std::string Level(int ilvl, const char *fmt, const std::string &text,
                         const std::string &start = "1",
                         const std::string &extra = "") {
  return "<w:lvl w:ilvl='" + std::to_string(ilvl) + "'><w:start w:val='" +
         start + "'/><w:numFmt w:val='" + fmt + "'/>" + extra +
         "<w:lvlText w:val='" + text + "'/></w:lvl>";
}

// One list (abstract and num `id`) with the given levels.
static std::string List(int id, const std::string &levels) {
  const std::string n = std::to_string(id);
  return "<w:abstractNum w:abstractNumId='" + n + "'>" + levels +
         "</w:abstractNum><w:num w:numId='" + n +
         "'><w:abstractNumId w:val='" + n + "'/></w:num>";
}

static std::string Next(Numbering *n, int num, int level = 0) {
  bool bullet = false;
  return n->Advance(num, level, &bullet);
}

static std::string Root(const std::string &body) {
  return "<w:numbering xmlns:w='w'>" + body + "</w:numbering>";
}

static void TestFormats() {
  Numbering n;
  Parse(&n, Root(List(1, Level(0, "lowerLetter", "%1", "26")) +
                 List(2, Level(0, "upperRoman", "%1", "1999")) +
                 List(3, Level(0, "ordinal", "%1", "11")) +
                 List(4, Level(0, "chineseCounting", "%1", "7")) +
                 List(5, Level(0, "none", "Part %1", "1")) +
                 List(6, Level(0, "decimal", "", "1")) +
                 List(7, Level(0, "bullet", "", "1"))));
  test::ExpectStrEq("letter z", Next(&n, 1).c_str(), "z");
  test::ExpectStrEq("letters double", Next(&n, 1).c_str(), "aa");
  test::ExpectStrEq("letters bb", Next(&n, 1).c_str(), "bb");
  test::ExpectStrEq("roman", Next(&n, 2).c_str(), "MCMXCIX");
  test::ExpectStrEq("11th", Next(&n, 3).c_str(), "11th");
  test::ExpectStrEq("12th", Next(&n, 3).c_str(), "12th");
  test::ExpectStrEq("unknown format is decimal", Next(&n, 4).c_str(), "7");
  test::ExpectStrEq("none keeps the literal text", Next(&n, 5).c_str(), "Part");
  test::ExpectStrEq("no level text, no marker", Next(&n, 6).c_str(), "");
  test::ExpectStrEq("no bullet text, no marker", Next(&n, 7).c_str(), "");
  test::ExpectStrEq("unknown list", Next(&n, 99).c_str(), "");
  test::ExpectStrEq("level out of range", Next(&n, 1, 9).c_str(), "");
}

// Untrusted values stay small and counters do not overflow.
static void TestHostileValues() {
  Numbering n;
  Parse(&n, Root(List(1, Level(0, "upperRoman", "%1", "2147483647")) +
                 List(2, Level(0, "lowerLetter", "%1", "99999999999999999999")) +
                 List(3, Level(0, "decimal", "%1%1%1%1%1%1%1%1%1%1%1%1%1%1%1%1"
                                             "%1%1%1%1%1%1%1%1%1%1%1%1%1%1%1%1",
                               "-5")) +
                 List(4, Level(0, "decimal", std::string(5000, 'x')))));
  test::ExpectStrEq("huge start is capped", Next(&n, 1).c_str(), "999999");
  test::ExpectStrEq("counter saturates", Next(&n, 1).c_str(), "999999");
  test::ExpectTrue("huge letters stay short", Next(&n, 2).size() < 16);
  test::ExpectTrue("marker is bounded", Next(&n, 3).size() <= 110);
  test::ExpectTrue("level text is bounded", Next(&n, 4).size() <= 64);
  test::ExpectEq("bad ids", docx_numbering::ParseId("-1") +
                                docx_numbering::ParseId("1e3") +
                                docx_numbering::ParseId("123456789012"), -3);
}

static void TestStyleLinkCycles() {
  Numbering n;
  Parse(&n, Root("<w:abstractNum w:abstractNumId='1'><w:numStyleLink w:val='B'/>"
                 "<w:styleLink w:val='A'/></w:abstractNum>"
                 "<w:abstractNum w:abstractNumId='2'><w:numStyleLink w:val='A'/>"
                 "<w:styleLink w:val='B'/></w:abstractNum>"
                 "<w:num w:numId='1'><w:abstractNumId w:val='1'/></w:num>"));
  test::ExpectStrEq("a style link cycle ends", Next(&n, 1).c_str(), "");
}

static void TestRestartsAndOverrides() {
  Numbering n;
  Parse(&n, Root("<w:abstractNum w:abstractNumId='1'>" +
                 Level(0, "decimal", "%1") + Level(1, "decimal", "%1.%2") +
                 Level(2, "decimal", "%3", "1", "<w:lvlRestart w:val='1'/>") +
                 "</w:abstractNum>"
                 "<w:num w:numId='1'><w:abstractNumId w:val='1'/></w:num>"
                 "<w:num w:numId='2'><w:abstractNumId w:val='1'/>"
                 "<w:lvlOverride w:ilvl='0'><w:startOverride w:val='1'/>"
                 "</w:lvlOverride></w:num>"));
  test::ExpectStrEq("skipped level", Next(&n, 1, 1).c_str(), "1.1");
  test::ExpectStrEq("parent after a skip", Next(&n, 1, 0).c_str(), "2");
  test::ExpectStrEq("third level", Next(&n, 1, 2).c_str(), "1");
  test::ExpectStrEq("second level after a skip", Next(&n, 1, 1).c_str(), "2.2");
  test::ExpectStrEq("waits for the first level", Next(&n, 1, 2).c_str(), "2");
  Next(&n, 1, 0);
  test::ExpectStrEq("first level restarts it", Next(&n, 1, 2).c_str(), "1");
  test::ExpectStrEq("override restarts", Next(&n, 2, 0).c_str(), "1");
  test::ExpectStrEq("once only", Next(&n, 2, 0).c_str(), "2");
  n.ResetCounters();
  test::ExpectStrEq("reset", Next(&n, 1, 0).c_str(), "1");
}

// Some generators write ten-digit ids.
static void TestLongIds() {
  Numbering n;
  Parse(&n, Root(List(1842673394, Level(0, "upperRoman", "%1."))));
  test::ExpectStrEq("ten-digit id", Next(&n, 1842673394).c_str(), "I.");
  test::ExpectEq("largest id", docx_numbering::ParseId("2147483647"), 2147483647);
  test::ExpectEq("past int", docx_numbering::ParseId("2147483648"), -1);
}

// isLgl turns letters and roman into digits; Word keeps a leading zero.
static void TestLegal() {
  Numbering n;
  Parse(&n, Root(List(1, Level(0, "upperRoman", "%1") +
                             Level(1, "decimalZero", "%1.%2", "1",
                                   "<w:isLgl/>"))));
  Next(&n, 1, 0);
  test::ExpectStrEq("legal numbering", Next(&n, 1, 1).c_str(), "1.01");
}

int main() {
  TestLegal();
  TestLongIds();
  TestFormats();
  TestHostileValues();
  TestStyleLinkCycles();
  TestRestartsAndOverrides();
  printf("test_docx_numbering: all passed\n");
  return 0;
}
