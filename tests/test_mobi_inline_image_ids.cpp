// Every inline image of a MOBI must survive the trip from the extractor to the
// paginated text, whatever its id. The id travels as two raw bytes inside the
// text, so ids whose bytes look like a newline or a blank are the risky ones.
#include "book/book.h"
#include "book/book_xml.h"
#include "formats/common/plain_text_stream.h"
#include "formats/mobi/mobi_safe_markup_extract.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {
std::vector<unsigned> g_drawn_images;
std::string g_text;
int g_failures = 0;
} // namespace

u16 Book::GetPageCount() { return 0; }
void xml::book::chardata(void *, const char *txt, int len) {
  // Line ends are layout, not content.
  for (int i = 0; i < len; ++i)
    if (txt[i] != '\n')
      g_text += txt[i];
}
namespace text_layout_utils {
PerfStats GetPerfStats() { return PerfStats(); }
}

namespace {
bool IsBlank(const std::string &l) {
  return l.find_first_not_of(" \t") == std::string::npos;
}
bool NoHeading(const std::string &, bool *strong) {
  *strong = false;
  return false;
}
bool Reject(const std::string &, bool, bool, bool, bool, bool) { return false; }
void AddChapter(Book *, const std::string &, u8) {}
bool Keep(parsedata_t *, int, int) { return true; }
void Image(parsedata_t *, u16 id, InlineImageContext) {
  g_drawn_images.push_back(id);
}
void Finalize(parsedata_t *) {}
void Confidence(Book *, bool) {}

// Same contract as Book::RegisterInlineImage: ids are 0-based and consecutive.
uint16_t RegisterImage(void *user, const std::string &) {
  return (uint16_t)(*static_cast<unsigned *>(user))++;
}

// Book with `count` distinct images; returns the ids that reach the page.
void Paginate(unsigned count, const char *after_image) {
  std::string html;
  for (unsigned i = 0; i < count; ++i) {
    char tag[64];
    std::snprintf(tag, sizeof(tag), "<p><img recindex=\"%u\"/>", i + 1);
    html += tag;
    html += after_image;
    html += "</p>";
  }
  html += "<p>The end</p>";

  unsigned registered = 0;
  mobi_safe_markup_extract::InlineImageCallbacks images;
  images.register_inline_image = RegisterImage;
  images.user_data = &registered;
  const std::string text =
      mobi_safe_markup_extract::ExtractToText(html, images);

  plain_text_stream::ContinueCallbacks c;
  c.is_blank_line = IsBlank;
  c.looks_like_plain_chapter_heading = NoHeading;
  c.should_accept_heuristic_heading = Reject;
  c.add_chapter_if_unique = AddChapter;
  c.apply_heading_keep_with_next = Keep;
  c.append_inline_image_to_parsedata = Image;
  c.finalize_plain_page = Finalize;
  c.set_non_epub_toc_confidence = Confidence;

  g_drawn_images.clear();
  g_text.clear();
  static parsedata_t base;
  base.book = reinterpret_cast<Book *>(&registered);
  plain_text_stream::State state;
  plain_text_stream::InitState(&state, base, text, false);
  std::vector<u32> cursors;
  while (!plain_text_stream::ContinueState(&state, text, 0, 0, 0, &cursors,
                                           NULL, c)) {
  }
}

void ExpectAllImages(const char *label, unsigned count,
                     const char *after_image) {
  Paginate(count, after_image);
  std::vector<unsigned> times(count, 0);
  unsigned unknown = 0;
  for (unsigned id : g_drawn_images)
    if (id < count)
      ++times[id];
    else
      ++unknown;
  std::string wrong;
  unsigned wrong_count = 0;
  for (unsigned id = 0; id < count; ++id)
    if (times[id] != 1 && ++wrong_count <= 12)
      wrong += " " + std::to_string(id);
  if (wrong_count || unknown) {
    std::fprintf(stderr,
                 "FAIL: %s: %u of %u ids not drawn exactly once "
                 "(first:%s), %u unknown ids drawn\n",
                 label, wrong_count, count, wrong.c_str(), unknown);
    ++g_failures;
  }
}

void ExpectNoStrayText(const char *label, const std::string &expected) {
  if (g_text != expected) {
    std::fprintf(stderr, "FAIL: %s: image ids leaked into the text\n", label);
    ++g_failures;
  }
}
} // namespace

int main() {
  // Small book first: the eleventh image already has the id of a newline.
  ExpectAllImages("40 images followed by text", 40, "x");
  ExpectNoStrayText("40 images followed by text",
                    std::string(40, 'x') + "The end");
  // The extractor trims blanks when the block closes right after the image.
  ExpectAllImages("40 images alone in their paragraph", 40, "");
  ExpectNoStrayText("40 images alone in their paragraph", "The end");
  // High byte 10 starts at id 2560 (13 at 3328).
  ExpectAllImages("3600 images followed by text", 3600, "x");
  return g_failures ? 1 : 0;
}
