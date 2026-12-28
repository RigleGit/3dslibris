// Markdown styles laid out and measured with the real fonts.
// Built by test_markdown_styles.sh through layout_fingerprint.sh.
#define main layout_fingerprint_main
#include "layout_fingerprint.cpp"
#undef main

#include "book/book_search_source.h"
#include "shared/text_token_utils.h"
#include "test_assert.h"

namespace {

void ExpectText(const std::string &label, const std::string &actual,
                const std::string &expected) {
  if (actual != expected)
    fprintf(stderr, "%s: got [%.200s] (%zu) expected %zu bytes\n", label.c_str(),
            actual.c_str(), actual.size(), expected.size());
  test::ExpectTrue(label.c_str(), actual == expected);
}

struct Opened {
  Text text;
  unsigned char orientation = 0, spacing = 1, indent = 0;
  bool yes = true, no = false;
  int align = 0;
  std::unique_ptr<Book> book;

  Opened(const char *fonts, const std::string &dir, const std::string &name,
         const std::string &markdown, int size) {
    FILE *fp = fopen((dir + "/" + name).c_str(), "wb");
    test::ExpectTrue("write book", fp != NULL);
    fwrite(markdown.data(), 1, markdown.size(), fp);
    fclose(fp);
    text.SetFontDir(fonts);
    test::ExpectEq("fonts load", text.Init(), 0);
    text.SetPixelSize((u8)size);
    text.SetOrientation(orientation);
    text.linespacing = 1;
    BookContext ctx;
    ctx.text = &text;
    ctx.paragraph_spacing = &spacing;
    ctx.paragraph_indent = &indent;
    ctx.publisher_text_indent = &yes;
    ctx.publisher_block_margins = &yes;
    ctx.publisher_horizontal_margins = &yes;
    ctx.text_align_mode = &align;
    ctx.hyphenation = &yes;
    ctx.disable_ebook_images = &no;
    ctx.orientation = &orientation;
    book.reset(new Book(ctx));
    book->SetFolderName(dir.c_str());
    book->SetFileName(name.c_str());
    book->format = app_flow_utils::DetectBookFormat(name.c_str());
    test::ExpectEq("book opens", (int)book_parser::Open(book.get()), 0);
  }
};

struct Face {
  bool bold, italic, mono;
  Face(bool b = false, bool i = false, bool m = false)
      : bold(b), italic(i), mono(m) {}
  u8 Style() const {
    if (mono)
      return bold ? (italic ? TEXT_STYLE_MONO_BOLDITALIC : TEXT_STYLE_MONO_BOLD)
                  : (italic ? TEXT_STYLE_MONO_ITALIC : TEXT_STYLE_MONO);
    return bold ? (italic ? TEXT_STYLE_BOLDITALIC : TEXT_STYLE_BOLD)
                : (italic ? TEXT_STYLE_ITALIC : TEXT_STYLE_REGULAR);
  }
  bool operator==(const Face &o) const {
    return bold == o.bold && italic == o.italic && mono == o.mono;
  }
};

// Every page is drawn from the regular face, so this walk follows the tokens as
// Page::Draw does and adds up the advances of the fonts it would draw with.
std::string Walk(Opened &o, const char *label, const Face *expected) {
  std::string letters;
  const int limit = o.text.display.width - o.text.margin.right;
  for (int n = 0; n < o.book->GetPageCount(); ++n) {
    const u32 *buf = o.book->GetPage(n)->GetBuffer();
    const size_t length = (size_t)o.book->GetPage(n)->GetLength();
    Face face;
    int x = o.text.margin.left;
    for (size_t i = 0; i < length;
         i = text_token_utils::NextToken(buf, length, i)) {
      const u32 c = buf[i];
      if (c == '\n' || c == TEXT_SCREEN_BREAK)
        x = o.text.margin.left;
      else if (c == TEXT_BOLD_ON || c == TEXT_BOLD_OFF)
        face.bold = c == TEXT_BOLD_ON;
      else if (c == TEXT_ITALIC_ON || c == TEXT_ITALIC_OFF)
        face.italic = c == TEXT_ITALIC_ON;
      else if (c == TEXT_MONO_ON || c == TEXT_MONO_OFF)
        face.mono = c == TEXT_MONO_ON;
      else if (c >= 32 && !text_token_utils::IsLayoutToken(c) &&
               text_token_utils::PayloadWords(c) == 0) {
        x += o.text.GetAdvance(c, face.Style());
        if (c == ' ')
          continue;
        const std::string where = std::string(label) + " page " +
                                  std::to_string(n) + " '" + (char)c + "'";
        test::ExpectTrue((where + " inside the right margin").c_str(),
                         x <= limit);
        if (expected)
          test::ExpectTrue((where + " keeps its style").c_str(),
                           face == *expected);
        letters.push_back((char)c);
      }
    }
  }
  return letters;
}

std::string Words(int count, std::string *letters) {
  static const char *const kWords[] = {"minimum", "wandering",  "MAMMOTH",
                                       "of",      "illuminate", "WWW"};
  std::string out;
  for (int i = 0; i < count; ++i) {
    const char *w = kWords[i % 6];
    out += (i ? " " : "") + std::string(w);
    *letters += w;
  }
  return out;
}

void LongParagraphs(const char *fonts, const std::string &dir) {
  std::string letters;
  const std::string words = Words(500, &letters);
  struct Case {
    const char *name, *mark;
    Face face;
  } cases[] = {{"bold.md", "**", {true, false, false}},
               {"italic.md", "*", {false, true, false}},
               {"mono.md", "`", {false, false, true}}};
  for (const Case &c : cases) {
    for (int size : {9, 14, 16}) {
      Opened o(fonts, dir, c.name, c.mark + words + c.mark + "\n", size);
      const std::string label =
          std::string(c.name) + " size " + std::to_string(size);
      test::ExpectTrue((label + " spans pages").c_str(),
                       o.book->GetPageCount() > 1);
      ExpectText(label + " keeps every letter",
                 Walk(o, label.c_str(), &c.face), letters);
    }
  }
}

bool Found(Book *book, const char *word) {
  text_search::Engine engine;
  test::ExpectTrue("query", engine.Configure(word, false));
  engine.Start(text_search::FromBook(book), text_search::Position(), false,
               true);
  while (engine.GetStatus() == text_search::Searching)
    engine.Pump(1000);
  return engine.GetStatus() == text_search::Found;
}

void HeadingsSearchAndCode(const char *fonts, const std::string &dir) {
  Opened o(fonts, dir, "mixed.md",
           "# A **bold** and `coded` title\n\n"
           "Some un*believ*able and **wonder**ful words.\n\n"
           "```\nif (x)\n    indented();\n```\n",
           14);
  test::ExpectEq("chapters", (int)o.book->GetChapters().size(), 1);
  ExpectText("chapter title has no style bytes",
             o.book->GetChapters()[0].title, "A bold and coded title");
  test::ExpectTrue("italic inside a word",
                   Found(o.book.get(), "unbelievable"));
  test::ExpectTrue("bold inside a word", Found(o.book.get(), "wonderful"));
  test::ExpectTrue("styled heading word", Found(o.book.get(), "coded title"));
  std::string page;
  Page *first = o.book->GetPage(0);
  for (int i = 0; i < first->GetLength(); ++i) {
    const u32 c = first->GetBuffer()[i];
    if (c >= 32 && c < 127)
      page.push_back((char)c);
  }
  test::ExpectTrue("code keeps its indentation",
                   page.find("    indented();") != std::string::npos);
  Walk(o, "mixed.md", NULL);
}

// A raw control byte in the source is text damage, not a style.
void RawControlBytes(const char *fonts, const std::string &dir) {
  Opened o(fonts, dir, "raw.md", "plain \x02text\x1a here\n", 14);
  const Face regular;
  ExpectText("raw bytes dropped", Walk(o, "raw.md", &regular),
             "plaintexthere");
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 3)
    return 2;
  const std::string dir = argv[2];
  SetCacheDir(dir);
  LongParagraphs(argv[1], dir);
  HeadingsSearchAndCode(argv[1], dir);
  RawControlBytes(argv[1], dir);
  printf("markdown styles: OK\n");
  return 0;
}
