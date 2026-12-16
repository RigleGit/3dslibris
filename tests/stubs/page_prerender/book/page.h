#pragma once
#include <3ds.h>
#include <vector>
class Book;
class Text;
class Page {
public:
  struct SelectableRenderEntry {};
  u32 *buf = nullptr;
  int length = 0;
  void Draw(Text *, Book *, int) {}
  const std::vector<SelectableRenderEntry> &GetRenderedSelectables() const {
    return selectables_;
  }

private:
  std::vector<SelectableRenderEntry> selectables_;
};
