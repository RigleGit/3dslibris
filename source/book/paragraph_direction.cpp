#include "book/paragraph_direction.h"

#include <algorithm>
#include <string.h>
#include <string>
#include <vector>

#include "book/bidi_line_order.h"
#include "book/book.h"
#include "book/page.h"
#include "parse.h"
#include "shared/text_unicode_utils.h"

extern "C" {
#include "mupdf/ucdn.h"
}

namespace paragraph_direction {
namespace {

bool BookLanguageIsRtl(const parsedata_t *p) {
  if (!p->book)
    return false;
  const std::string &lang = p->book->GetLanguage();
  if (lang.size() < 2 || (lang.size() > 2 && lang[2] != '-' && lang[2] != '_'))
    return false;
  static const char *const kRtl[] = {"ar", "he", "iw", "fa", "ur", "yi"};
  const char code[3] = {(char)(lang[0] | 0x20), (char)(lang[1] | 0x20), 0};
  for (size_t i = 0; i < sizeof(kRtl) / sizeof(kRtl[0]); ++i)
    if (!strcmp(code, kRtl[i]))
      return true;
  return false;
}

// Puts the marker where the paragraph began, ahead of anything it has laid out.
void InsertMarker(parsedata_t *p) {
  const int at = std::min(p->paragraph_start, (int)p->buflen);
  if (p->buflen + 1 >= PAGEBUFSIZE)
    return;
  for (int i = p->buflen; i > at; --i)
    p->buf[i] = p->buf[i - 1];
  p->buf[at] = TEXT_PARAGRAPH_RTL;
  p->buflen++;
  for (size_t i = 0; i < p->search_events.size(); ++i)
    if ((int)(p->search_events[i] >> 5) >= at)
      p->search_events[i] += 1u << 5;
  p->tail = BufferTail();
}

} // namespace

void Set(parsedata_t *p, Direction direction) {
  if (!p || p->paragraph_direction != UNDECIDED || direction == UNDECIDED)
    return;
  p->paragraph_direction = direction;
  if (direction == RIGHT_TO_LEFT)
    InsertMarker(p);
}

void NoteText(parsedata_t *p, const char *text, size_t len) {
  if (!p || !text)
    return;
  const bool rtl_book = BookLanguageIsRtl(p);
  for (size_t at = 0; p->paragraph_direction == UNDECIDED && at < len;) {
    uint32_t cp = 0;
    const size_t used = text_unicode_utils::DecodeNextDisplayCodepoint(
        text + at, len - at, &cp);
    if (!used) {
      at++;
      continue;
    }
    at += used;
    if (cp <= ' ')
      continue;
    p->paragraph_has_text = true;
    const int bidi_class = ucdn_get_bidi_class(cp);
    if (bidi_class == UCDN_BIDI_CLASS_R || bidi_class == UCDN_BIDI_CLASS_AL) {
      Set(p, RIGHT_TO_LEFT);
    } else if (bidi_class == UCDN_BIDI_CLASS_L) {
      p->paragraph_has_ltr_letter = true;
      if (!rtl_book)
        Set(p, LEFT_TO_RIGHT);
    }
  }
}

void End(parsedata_t *p) {
  if (!p)
    return;
  if (p->paragraph_has_text && !p->paragraph_has_ltr_letter &&
      BookLanguageIsRtl(p))
    Set(p, RIGHT_TO_LEFT);
  if (p->paragraph_direction == RIGHT_TO_LEFT)
    parse_append_page_byte(p, TEXT_PARAGRAPH_LTR);
  p->paragraph_direction = UNDECIDED;
  p->paragraph_has_text = false;
  p->paragraph_has_ltr_letter = false;
  p->paragraph_start = p->buflen;
}

void StorePage(Page *page, const u32 *buf, int len,
               const page_search::Events &events, u8 book_pixel_size) {
  std::vector<u32> drawn;
  page_search::Events drawn_events;
  if (bidi_line_order::Apply(buf, len, events, book_pixel_size, &drawn,
                             &drawn_events)) {
    page->SetBuffer(drawn.data(), (int)drawn.size());
    page->SetSearchEvents(drawn_events);
  } else {
    page->SetBuffer(buf, len);
    page->SetSearchEvents(events);
  }
}

} // namespace paragraph_direction
