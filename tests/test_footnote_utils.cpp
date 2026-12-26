#include "reader/back_stack.h"
#include "reader/footnote_utils.h"
#include "shared/text_token_constants.h"

#include <string>
#include <vector>

#include "test_assert.h"

using footnote_utils::ExtractLinkLabel;
using footnote_utils::ExtractNote;
using footnote_utils::FindNote;
using footnote_utils::LooksLikeNoteLabel;

typedef std::vector<uint32_t> Tokens;

static Tokens Utf(const char *s) {
  Tokens t;
  for (; *s; ++s)
    t.push_back((unsigned char)*s);
  return t;
}

static void Append(Tokens *t, const char *s) {
  Tokens u = Utf(s);
  t->insert(t->end(), u.begin(), u.end());
}

static std::string Str(const Tokens &t) {
  std::string s;
  for (size_t i = 0; i < t.size(); ++i)
    s.push_back(t[i] < 128 ? (char)t[i] : '?');
  return s;
}

static Tokens Label(const char *s) { return Utf(s); }

// --- attribute detection -----------------------------------------------------

static void TestAttrsMarkNoteRef() {
  const char *epub[] = {"href", "#n1", "epub:type", "noteref", 0};
  test::ExpectTrue("epub:type noteref", footnote_utils::AttrsMarkNoteRef(epub));
  const char *multi[] = {"epub:type", "noteref footnote", "href", "#a", 0};
  test::ExpectTrue("noteref among tokens",
                   footnote_utils::AttrsMarkNoteRef(multi));
  const char *role[] = {"role", "doc-noteref", 0};
  test::ExpectTrue("doc-noteref role", footnote_utils::AttrsMarkNoteRef(role));
  const char *fb2[] = {"l:href", "#n_1", "type", "note", 0};
  test::ExpectTrue("fb2 type=note", footnote_utils::AttrsMarkNoteRef(fb2));
  const char *plain[] = {"href", "#x", "class", "noteref-style", 0};
  test::ExpectFalse("class is not an attribute marker",
                    footnote_utils::AttrsMarkNoteRef(plain));
  const char *mime[] = {"type", "text/css", 0};
  test::ExpectFalse("unrelated type value",
                    footnote_utils::AttrsMarkNoteRef(mime));
  const char *backlink[] = {"epub:type", "backlink", "role", "doc-backlink", 0};
  test::ExpectFalse("backlink is not a note reference",
                    footnote_utils::AttrsMarkNoteRef(backlink));
  test::ExpectFalse("null attr list", footnote_utils::AttrsMarkNoteRef(0));
}

static void TestHrefMarker() {
  const std::string marked = footnote_utils::MarkNoteHref("ch1.xhtml#n1");
  test::ExpectTrue("marked", footnote_utils::IsMarkedNoteHref(marked));
  test::ExpectFalse("plain not marked",
                    footnote_utils::IsMarkedNoteHref("ch1.xhtml#n1"));
  test::ExpectStrEq("strip", footnote_utils::StripNoteMarker(marked).c_str(),
                    "ch1.xhtml#n1");
  test::ExpectStrEq("strip plain",
                    footnote_utils::StripNoteMarker("a#b").c_str(), "a#b");
  test::ExpectStrEq("mark is idempotent",
                    footnote_utils::MarkNoteHref(marked).c_str(), marked.c_str());
}

// --- labels ------------------------------------------------------------------

static void TestLooksLikeNoteLabel() {
  test::ExpectTrue("digit", LooksLikeNoteLabel(Label("1")));
  test::ExpectTrue("bracketed", LooksLikeNoteLabel(Label("[12]")));
  test::ExpectTrue("star", LooksLikeNoteLabel(Label("*")));
  test::ExpectTrue("letter", LooksLikeNoteLabel(Label("a")));
  test::ExpectFalse("word", LooksLikeNoteLabel(Label("chapter")));
  test::ExpectFalse("phrase", LooksLikeNoteLabel(Label("see 1")));
  test::ExpectFalse("empty", LooksLikeNoteLabel(Label("")));
  test::ExpectFalse("too long", LooksLikeNoteLabel(Label("1234567")));
}

static void TestExtractLinkLabelSkipsStyleTokens() {
  Tokens t = Utf("see ");
  const size_t link = t.size();
  t.push_back(TEXT_SUPERSCRIPT_ON);
  Append(&t, "[3]");
  t.push_back(TEXT_SUPERSCRIPT_OFF);
  t.push_back(TEXT_LINK_END);
  Append(&t, " after");
  Tokens label;
  test::ExpectTrue("label found", ExtractLinkLabel(&t[0], t.size(), link, &label));
  test::ExpectStrEq("label text", Str(label).c_str(), "[3]");
}

static void TestExtractLinkLabelStopsEarly() {
  Tokens t = Utf("a very long link text that is not a label");
  t.push_back(TEXT_LINK_END);
  Tokens label;
  ExtractLinkLabel(&t[0], t.size(), 0, &label);
  test::ExpectTrue("bounded", label.size() <= footnote_utils::kMaxLabelChars + 1);
  test::ExpectFalse("not label-like", LooksLikeNoteLabel(label));
}

// --- note extraction ---------------------------------------------------------

static void TestExtractNoteSoftWrapTrusted() {
  Tokens t;
  Append(&t, "Chapter notes");
  t.push_back('\n');
  Append(&t, "1. First note wraps over");
  t.push_back(TEXT_SOFT_WRAP);
  t.push_back('\n');
  Append(&t, "two lines.");
  t.push_back('\n');
  Append(&t, "2. Second note.");
  t.push_back('\n');
  Tokens note;
  test::ExpectTrue("note 1",
                   ExtractNote(&t[0], t.size(), Label("1"), true, &note));
  test::ExpectStrEq("note 1 text", Str(note).c_str(),
                    "1. First note wraps over two lines.");
  test::ExpectTrue("note 2",
                   ExtractNote(&t[0], t.size(), Label("2"), false, &note));
  test::ExpectStrEq("note 2 text", Str(note).c_str(), "2. Second note.");
}

static void TestExtractNoteLegacyPageUsesLabelLookahead() {
  // No TEXT_SOFT_WRAP anywhere: wrapped lines look like paragraph ends.
  Tokens t = Utf("1. First note that wraps\nonto a second line\n"
                 "2. Second note\n\nUnrelated trailing paragraph\n");
  Tokens note;
  test::ExpectTrue("legacy 1",
                   ExtractNote(&t[0], t.size(), Label("1"), false, &note));
  test::ExpectStrEq("merged wrapped line", Str(note).c_str(),
                    "1. First note that wraps onto a second line");
  test::ExpectTrue("legacy 2",
                   ExtractNote(&t[0], t.size(), Label("[2]"), false, &note));
  test::ExpectStrEq("stops at blank line", Str(note).c_str(), "2. Second note");
}

static void TestExtractNoteStripsTokensAndBackArrow() {
  Tokens t;
  t.push_back(TEXT_ITALIC_ON);
  Append(&t, "7 ");
  t.push_back(TEXT_ITALIC_OFF);
  t.push_back(TEXT_COLOR);
  t.push_back(TEXT_COLOR_FLAG | 0x112233);
  Append(&t, "Cf. Smith, p. 12.");
  t.push_back(TEXT_LINK_START);
  t.push_back(5);
  Append(&t, " ");
  t.push_back(0x21A9);
  t.push_back(TEXT_LINK_END);
  t.push_back('\n');
  Tokens note;
  test::ExpectTrue("tokens stripped",
                   ExtractNote(&t[0], t.size(), Label("7"), true, &note));
  test::ExpectStrEq("clean text", Str(note).c_str(), "7 Cf. Smith, p. 12.");
}

static void TestExtractNoteLabelMustNotMatchLongerNumber() {
  Tokens t = Utf("10. Tenth note\n1. First note\n");
  Tokens note;
  test::ExpectTrue("1 not 10",
                   ExtractNote(&t[0], t.size(), Label("1"), false, &note));
  test::ExpectStrEq("first", Str(note).c_str(), "1. First note");
}

static void TestExtractNoteShortBlockLimit() {
  std::string longnote = "1. ";
  for (int i = 0; i < 200; ++i)
    longnote += "word ";
  longnote += "\n";
  Tokens t = Utf(longnote.c_str());
  Tokens note;
  test::ExpectFalse("unmarked long block is not a footnote",
                    ExtractNote(&t[0], t.size(), Label("1"), false, &note));
  test::ExpectTrue("marked long block is truncated",
                   ExtractNote(&t[0], t.size(), Label("1"), true, &note));
  test::ExpectTrue("truncated to cap",
                   note.size() <= footnote_utils::kMarkedMaxChars + 1);
  test::ExpectEqU("heuristic cap documented",
                  (unsigned)footnote_utils::kHeuristicMaxChars, 600u);
}

// A note can sit across two pages: its anchor, or its number, stays behind
// when the text moves to the next one.
static void TestFindNoteAcrossPages() {
  Tokens note;
  bool cut = false;
  const Tokens before = Utf("8 Eighth note\n9 Ninth note\n");
  const Tokens after = Utf("10 Tenth note\n11 Eleventh note\n");
  test::ExpectFalse("not on its own page",
                    FindNote(before, NULL, Label("10"), true, &note, &cut));
  test::ExpectTrue("moved to the next page",
                   FindNote(before, &after, Label("10"), true, &note, &cut));
  test::ExpectStrEq("moved note", Str(note).c_str(), "10 Tenth note");
  test::ExpectFalse("only the block that opens the next page",
                    FindNote(before, &after, Label("11"), true, &note, &cut));

  const Tokens number = Utf("9 Ninth note\n10\n");
  const Tokens text = Utf("Tenth note\n11\nEleventh note\n");
  test::ExpectFalse("a number is not a note",
                    FindNote(number, NULL, Label("10"), true, &note, &cut));
  test::ExpectTrue("text on the next page",
                   FindNote(number, &text, Label("10"), true, &note, &cut));
  test::ExpectStrEq("joined note", Str(note).c_str(), "10 Tenth note");

  Tokens start = Utf("9 Ninth note\n10 Tenth note goes");
  start.push_back(TEXT_SOFT_WRAP);
  start.push_back('\n');
  Tokens rest = Utf("on here\n11 Eleventh note\n");
  test::ExpectTrue("beginning of a cut note",
                   FindNote(start, NULL, Label("10"), true, &note, &cut));
  test::ExpectTrue("known to be cut", cut);
  test::ExpectTrue("whole cut note",
                   FindNote(start, &rest, Label("10"), true, &note, &cut));
  test::ExpectStrEq("both halves", Str(note).c_str(), "10 Tenth note goes on here");
  test::ExpectTrue("complete note",
                   FindNote(start, NULL, Label("9"), true, &note, &cut));
  test::ExpectFalse("not cut", cut);
}

static void TestExtractNoteFallbacks() {
  Tokens t = Utf("Plain paragraph, no label here.\n");
  Tokens note;
  test::ExpectFalse("unmarked needs a label match",
                    ExtractNote(&t[0], t.size(), Label("3"), false, &note));
  test::ExpectTrue("marked short page is the note",
                   ExtractNote(&t[0], t.size(), Label("3"), true, &note));
  test::ExpectStrEq("whole page", Str(note).c_str(),
                    "Plain paragraph, no label here.");
  Tokens none;
  test::ExpectFalse("empty page",
                    ExtractNote(none.data(), 0, Label("1"), true, &note));
}

static void TestExtractNoteLabelAloneOnLine() {
  Tokens t;
  Append(&t, "*");
  t.push_back('\n');
  Append(&t, "The asterisk note.");
  t.push_back('\n');
  Tokens note;
  test::ExpectTrue("label then text on next line",
                   ExtractNote(&t[0], t.size(), Label("*"), false, &note));
  test::ExpectStrEq("joined", Str(note).c_str(), "* The asterisk note.");
}

static void TestDocxNoteKeepsItsParagraphs() {
  Tokens t = Utf("Notes\n\n[1] First paragraph.\n\n"
                 "2. a list item inside it\n\nLast paragraph.\n\n"
                 "[2] Second note.\n\n[e1] An endnote.\n\n");
  Tokens note;
  test::ExpectTrue("docx note",
                   footnote_utils::ExtractDocxNote(t.data(), t.size(), NULL, 0,
                                                   Label("[1]"), &note));
  test::ExpectStrEq("all its paragraphs", Str(note).c_str(),
                    "[1] First paragraph. 2. a list item inside it Last "
                    "paragraph.");
  // A list item that reads like the label is not where the note starts.
  test::ExpectTrue("second docx note",
                   footnote_utils::ExtractDocxNote(t.data(), t.size(), NULL, 0,
                                                   Label("[2]"), &note));
  test::ExpectStrEq("stops at an endnote", Str(note).c_str(),
                    "[2] Second note.");
  test::ExpectTrue("endnote",
                   footnote_utils::ExtractDocxNote(t.data(), t.size(), NULL, 0,
                                                   Label("[e1]"), &note));
  test::ExpectStrEq("endnote text", Str(note).c_str(), "[e1] An endnote.");
  test::ExpectFalse("note not on this page",
                    footnote_utils::ExtractDocxNote(t.data(), t.size(), NULL, 0,
                                                    Label("[7]"), &note));
}

static void TestDocxNoteAcrossPages() {
  Tokens page = Utf("[3] Starts here and\n\n");
  Tokens more = Utf("goes on overleaf.\n\n[4] Next.\n\n");
  Tokens other = Utf("\n[4] Next.\n\n");
  Tokens note;
  footnote_utils::ExtractDocxNote(page.data(), page.size(), more.data(),
                                  more.size(), Label("[3]"), &note);
  test::ExpectEqU("continues: ellipsis", note.empty() ? 0 : note.back(),
                  0x2026);
  footnote_utils::ExtractDocxNote(page.data(), page.size(), other.data(),
                                  other.size(), Label("[3]"), &note);
  test::ExpectStrEq("next page is another note", Str(note).c_str(),
                    "[3] Starts here and");
  std::string longnote = "[5] ";
  for (int i = 0; i < 300; ++i)
    longnote += "word\n\nmore ";
  Tokens big = Utf(longnote.c_str());
  test::ExpectTrue("long note",
                   footnote_utils::ExtractDocxNote(big.data(), big.size(), NULL,
                                                   0, Label("[5]"), &note));
  test::ExpectEqU("capped", note.size(), footnote_utils::kMarkedMaxChars + 1);
  test::ExpectEqU("cap ellipsis", note.back(), 0x2026);
}

static void TestContainsRtl() {
  Tokens latin = Utf("hello");
  Tokens arabic;
  arabic.push_back(0x0645);
  arabic.push_back(0x0631);
  test::ExpectFalse("latin", footnote_utils::ContainsRtl(latin));
  test::ExpectTrue("arabic", footnote_utils::ContainsRtl(arabic));
}

// --- wrapping and scrolling --------------------------------------------------

static int Fixed(void *, uint32_t) { return 10; }

static void TestWrapNote() {
  Tokens t = Utf("aaa bbb ccc dddddddd");
  std::vector<footnote_utils::LineSpan> lines;
  footnote_utils::WrapNote(t, 80, Fixed, 0, &lines); // 8 chars per line
  test::ExpectEq("line count", (int)lines.size(), 3);
  test::ExpectEq("l0 len", (int)lines[0].length, 7); // "aaa bbb"
  test::ExpectEq("l1 begin", (int)lines[1].begin, 8);
  test::ExpectEq("l1 len", (int)lines[1].length, 3); // "ccc"
  test::ExpectEq("l2 len", (int)lines[2].length, 8); // "dddddddd"

  Tokens word = Utf("abcdefghijklmnopqrst");
  footnote_utils::WrapNote(word, 80, Fixed, 0, &lines);
  test::ExpectEq("long word is split", (int)lines.size(), 3);
  test::ExpectEq("split width", (int)lines[0].length, 8);

  footnote_utils::WrapNote(Tokens(), 80, Fixed, 0, &lines);
  test::ExpectEq("empty text", (int)lines.size(), 0);
}

static void TestClampScroll() {
  test::ExpectEq("negative", footnote_utils::ClampScroll(-3, 10, 4), 0);
  test::ExpectEq("past end", footnote_utils::ClampScroll(99, 10, 4), 6);
  test::ExpectEq("fits", footnote_utils::ClampScroll(5, 3, 4), 0);
  test::ExpectEq("inside", footnote_utils::ClampScroll(2, 10, 4), 2);
}

// --- back stack --------------------------------------------------------------

static void TestBackStackBasics() {
  reader::BackStack s;
  uint16_t p = 0;
  test::ExpectTrue("starts empty", s.Empty());
  test::ExpectFalse("pop empty", s.Pop(&p));
  s.Push(10);
  s.Push(20);
  test::ExpectEqU("size", s.Size(), 2u);
  test::ExpectTrue("pop", s.Pop(&p));
  test::ExpectEq("lifo", p, 20);
  test::ExpectTrue("pop2", s.Pop(&p));
  test::ExpectEq("lifo2", p, 10);
  test::ExpectTrue("empty again", s.Empty());
}

static void TestBackStackIgnoresRepeatedTop() {
  reader::BackStack s;
  s.Push(5);
  s.Push(5);
  test::ExpectEqU("duplicate top ignored", s.Size(), 1u);
  s.Push(6);
  s.Push(5);
  test::ExpectEqU("non-adjacent duplicate kept", s.Size(), 3u);
}

static void TestBackStackBoundDropsOldest() {
  reader::BackStack s;
  for (unsigned i = 1; i <= reader::BackStack::kCapacity + 4; ++i)
    s.Push((uint16_t)i);
  test::ExpectEqU("bounded", s.Size(), reader::BackStack::kCapacity);
  uint16_t p = 0;
  s.Pop(&p);
  test::ExpectEq("newest kept", p, (int)reader::BackStack::kCapacity + 4);
  uint16_t last = 0;
  while (s.Pop(&p))
    last = p;
  test::ExpectEq("oldest dropped", last, 5);
  s.Push(1);
  s.Clear();
  test::ExpectTrue("clear", s.Empty());
}

int main() {
  TestAttrsMarkNoteRef();
  TestHrefMarker();
  TestLooksLikeNoteLabel();
  TestExtractLinkLabelSkipsStyleTokens();
  TestExtractLinkLabelStopsEarly();
  TestExtractNoteSoftWrapTrusted();
  TestExtractNoteLegacyPageUsesLabelLookahead();
  TestExtractNoteStripsTokensAndBackArrow();
  TestExtractNoteLabelMustNotMatchLongerNumber();
  TestExtractNoteShortBlockLimit();
  TestExtractNoteFallbacks();
  TestFindNoteAcrossPages();
  TestExtractNoteLabelAloneOnLine();
  TestDocxNoteKeepsItsParagraphs();
  TestDocxNoteAcrossPages();
  TestContainsRtl();
  TestWrapNote();
  TestClampScroll();
  TestBackStackBasics();
  TestBackStackIgnoresRepeatedTop();
  TestBackStackBoundDropsOldest();
  printf("test_footnote_utils: all passed\n");
  return 0;
}
