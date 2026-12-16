#pragma once
#include "book/page.h"
#include <list>
class Book {
public:
  Page page;
  std::list<u16> bookmarks;
  Page *GetPage(int) { return &page; }
  int GetPageCount() const { return 10; }
  int GetPosition() const { return 0; }
  int GetOrientation() const { return 0; }
  unsigned GetLayoutRevision() const { return 1; }
  int GetFocusedInlineLinkIndex() const { return -1; }
  const std::list<u16> &GetBookmarks() const { return bookmarks; }
  bool IsReflowPageReady(int) const { return true; }
  bool IsFixedLayout() const { return false; }
  bool HasPendingReflowNavigation() const { return false; }
  void TrimReflowPageCache() {}
};
