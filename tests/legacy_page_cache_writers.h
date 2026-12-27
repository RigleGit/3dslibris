#pragma once
// Writes the page caches that older versions left on the SD card: EPUB v29 and
// MOBI v28. The app only reads them now, so the tests make their own copies.
#include "book/book.h"
#include "book/page.h"

#include <cstdio>
#include <string>

namespace legacy_cache {

inline void Put(FILE *fp, const void *data, size_t size) {
  if (size)
    fwrite(data, 1, size, fp);
}
inline void Put16(FILE *fp, u16 v) { Put(fp, &v, 2); }
inline void Put32(FILE *fp, u32 v) { Put(fp, &v, 4); }
inline void PutString(FILE *fp, const std::string &s, size_t maximum) {
  const u16 n = (u16)(s.size() < maximum ? s.size() : maximum);
  Put16(fp, n);
  Put(fp, s.data(), n);
}
inline void PutWords(FILE *fp, const u32 *words, size_t count) {
  Put16(fp, (u16)count);
  Put(fp, words, count * 4);
}
inline void PutPagesAndSearch(FILE *fp, Book &book) {
  for (int i = 0; i < book.GetPageCount(); ++i)
    PutWords(fp, book.GetPage(i)->GetBuffer(), book.GetPage(i)->GetLength());
  for (int i = 0; i < book.GetPageCount(); ++i) {
    const auto &events = book.GetPage(i)->GetSearchEvents();
    PutWords(fp, events.data(), events.size());
  }
}
inline void PutChapters(FILE *fp, Book &book) {
  for (const auto &chapter : book.GetChapters()) {
    Put16(fp, chapter.page);
    Put(fp, &chapter.level, 1);
    PutString(fp, chapter.title, 2048);
  }
}
inline std::string Title(Book &book) {
  const std::string title = book.GetTitle() ? book.GetTitle() : "";
  return title.substr(0, 1000);
}

inline bool WriteEpubV29(Book &book, const std::string &path) {
  FILE *fp = fopen(path.c_str(), "wb");
  if (!fp)
    return false;
  const std::string title = Title(book);
  u32 docs = 0, anchors = 0;
  for (const auto &v : book.GetChapterDocStartPages())
    docs += v.second < book.GetPageCount();
  for (const auto &v : book.GetChapterAnchorPages())
    anchors += v.second < book.GetPageCount();
  Put32(fp, 0x45504347U);
  Put16(fp, 29);
  Put16(fp, (u16)title.size());
  Put32(fp, book.GetPageCount());
  Put32(fp, (u32)book.GetChapters().size());
  Put32(fp, docs);
  Put32(fp, anchors);
  Put32(fp, book.GetInlineImageCount());
  Put32(fp, book.GetInlineLinkHrefCount());
  Put(fp, title.data(), title.size());
  PutPagesAndSearch(fp, book);
  PutChapters(fp, book);
  for (const auto &v : book.GetChapterDocStartPages())
    if (v.second < book.GetPageCount()) {
      Put16(fp, v.second);
      PutString(fp, v.first, 2048);
    }
  for (const auto &v : book.GetChapterAnchorPages())
    if (v.second < book.GetPageCount()) {
      Put16(fp, v.second);
      PutString(fp, v.first, 2048);
    }
  for (unsigned i = 0; i < book.GetInlineImageCount(); ++i)
    PutString(fp, *book.GetInlineImagePath((u16)i), 2048);
  for (unsigned i = 0; i < book.GetInlineLinkHrefCount(); ++i)
    PutString(fp, *book.GetInlineLinkHref((u16)(i + 1)), 2048);
  const bool ok = !ferror(fp);
  return fclose(fp) == 0 && ok;
}

inline bool WriteMobiV28(Book &book, const std::string &path) {
  FILE *fp = fopen(path.c_str(), "wb");
  if (!fp)
    return false;
  const std::string title = Title(book);
  Put32(fp, 0x4D504347U);
  Put16(fp, 28);
  Put16(fp, (u16)title.size());
  Put32(fp, book.GetPageCount());
  Put32(fp, (u32)book.GetChapters().size());
  Put32(fp, book.GetInlineImageCount());
  const u8 quality[2] = {(u8)book.GetTocQuality(), 0};
  Put(fp, quality, 2);
  Put16(fp, 0);
  Put16(fp, book.GetTocDirectCount());
  Put16(fp, book.GetTocHeuristicCount());
  Put16(fp, book.GetTocUnresolvedCount());
  Put16(fp, 0); // header padding
  Put(fp, title.data(), title.size());
  PutPagesAndSearch(fp, book);
  PutChapters(fp, book);
  for (unsigned i = 0; i < book.GetInlineImageCount(); ++i) {
    PutString(fp, *book.GetInlineImagePath((u16)i), 2048);
    const u8 follow = book.GetInlineImageFollowTextLines((u16)i);
    Put(fp, &follow, 1);
  }
  const bool ok = !ferror(fp);
  return fclose(fp) == 0 && ok;
}

} // namespace legacy_cache
