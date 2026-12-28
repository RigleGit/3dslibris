#include "formats/mobi/mobi_image_token.h"
#include "formats/mobi/mobi_link_token.h"
#include "formats/mobi/mobi_safe_markup_extract.h"
#include "shared/text_token_constants.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

[[noreturn]] void Fail(const std::string &msg) {
  std::fprintf(stderr, "%s\n", msg.c_str());
  std::exit(1);
}

void ExpectEq(const char *label, const std::string &actual,
              const std::string &expected) {
  if (actual != expected) {
    Fail(std::string(label) + ": expected [" + expected + "], got [" + actual +
         "]");
  }
}

struct FakeInlineImageRegistry {
  std::vector<std::string> paths;
};

uint16_t RegisterInlineImage(void *user_data, const std::string &path) {
  FakeInlineImageRegistry *registry =
      static_cast<FakeInlineImageRegistry *>(user_data);
  registry->paths.push_back(path);
  return (uint16_t)(registry->paths.size() - 1);
}

void TestParagraphsAndEntities() {
  const std::string html =
      "<html><body><p>Hello &amp; welcome</p><p>World</p></body></html>";
  ExpectEq("paragraphs", mobi_safe_markup_extract::ExtractToText(html),
           "Hello & welcome\n\nWorld");
}

// A control character written as an entity would read as a marker or a page
// token; raw ones are already dropped.
void TestControlCharactersAreDropped() {
  ExpectEq("control entities",
           mobi_safe_markup_extract::ExtractToText(
               "<p>a&#2;&#x06;&#15;\x1a" "b&#9;c</p>"),
           "ab\tc");
}

void TestScriptAndStyleAreIgnored() {
  const std::string html =
      "<style>.x{color:red}</style><script>alert('x')</script><p>Visible</p>";
  ExpectEq("script/style", mobi_safe_markup_extract::ExtractToText(html),
           "Visible");
}

void TestListItemsGetSimpleBullets() {
  const std::string html = "<ul><li>One</li><li>Two</li></ul>";
  ExpectEq("list items", mobi_safe_markup_extract::ExtractToText(html),
           "- One\n\n- Two");
}

void TestInlineImagesBecomeTokens() {
  FakeInlineImageRegistry registry;
  mobi_safe_markup_extract::InlineImageCallbacks callbacks;
  callbacks.register_inline_image = RegisterInlineImage;
  callbacks.user_data = &registry;

  const std::string html = "<p>Before</p><p><img recindex=\"42\"/>After</p>";
  const std::string actual =
      mobi_safe_markup_extract::ExtractToText(html, callbacks);

  if (registry.paths.size() != 1 || registry.paths[0] != "mobi:img:42") {
    Fail("inline image path registration failed");
  }
  if (actual.size() < 4) {
    Fail("inline image token output too short");
  }
  const size_t token_pos = actual.find((char)TEXT_IMAGE_LEADING_PARAGRAPH);
  if (token_pos == std::string::npos || token_pos + 3 >= actual.size() ||
      (unsigned char)actual[token_pos + 1] != TEXT_IMAGE ||
      mobi_image_token::Decode((unsigned char)actual[token_pos + 2],
                               (unsigned char)actual[token_pos + 3]) != 0) {
    Fail("inline image token sequence mismatch");
  }
}

static uint16_t RegisterLink(void *user, uint32_t filepos) {
  std::vector<uint32_t> *targets = static_cast<std::vector<uint32_t> *>(user);
  targets->push_back(filepos);
  return (uint16_t)targets->size();
}

static std::string LinkToken(unsigned id) {
  unsigned char hi, lo;
  mobi_link_token::Encode(id, &hi, &lo);
  std::string t;
  t.push_back((char)TEXT_IMAGE);
  t.push_back((char)hi);
  t.push_back((char)lo);
  return t;
}

void TestLinksBecomeTokens() {
  std::vector<uint32_t> targets;
  mobi_safe_markup_extract::InlineImageCallbacks callbacks;
  callbacks.register_link = RegisterLink;
  callbacks.user_data = &targets;
  const std::string html =
      "<p>See <a filepos=0000000123>the note</a>, <a href=\"x\">plain</a> and "
      "<a FILEPOS=\"0000000456\"> </a><a id=n></a>.</p>"
      "<p><a filepos=0000000789>open";
  const std::string expect = std::string("See ") + LinkToken(1) + "the note" +
                             LinkToken(0) + ", plain and ." + "\n\n" +
                             LinkToken(3) + "open" + LinkToken(0);
  const std::string actual = mobi_safe_markup_extract::ExtractToText(html, callbacks);
  ExpectEq("link tokens", actual, expect);
  if (targets.size() != 3 || targets[0] != 123 || targets[1] != 456 ||
      targets[2] != 789)
    Fail("link targets registered");
  // Without a link callback the anchors vanish as before.
  ExpectEq("anchors without a callback",
           mobi_safe_markup_extract::ExtractToText("<p>a <a filepos=1>b</a></p>"),
           "a b");
  // The incremental stream gives the same bytes, fed in small pieces.
  std::vector<uint32_t> stream_targets;
  callbacks.user_data = &stream_targets;
  mobi_safe_markup_extract::Stream stream;
  if (!stream.Begin(callbacks, NULL, html.size()))
    Fail("stream begin");
  std::string drained;
  for (size_t i = 0; i < html.size(); i += 5) {
    const size_t n = std::min<size_t>(5, html.size() - i);
    stream.Feed(html.data() + i, n, i + n >= html.size());
    stream.Drain(&drained);
  }
  stream.Drain(&drained);
  ExpectEq("stream link tokens", drained, expect);
}

} // namespace

int main() {
  TestParagraphsAndEntities();
  TestControlCharactersAreDropped();
  TestScriptAndStyleAreIgnored();
  TestListItemsGetSimpleBullets();
  TestInlineImagesBecomeTokens();
  TestLinksBecomeTokens();
  return 0;
}
