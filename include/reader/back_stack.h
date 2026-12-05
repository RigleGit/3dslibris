/*
    3dslibris - back_stack.h

    Bounded "back" history for reader navigation. Link jumps and TOC/chapter
    jumps push the page they leave; the back action pops it. Pure header so
    host tests can exercise the bounds without the 3DS toolchain.
*/

#pragma once

#include <stdint.h>

namespace reader {

class BackStack {
public:
  static const unsigned kCapacity = 16;

  BackStack() : count_(0) {}

  // Records the page being left. A repeat of the top entry is ignored; when
  // full, the oldest entry is dropped.
  void Push(uint16_t page) {
    if (count_ > 0 && items_[count_ - 1] == page)
      return;
    if (count_ == kCapacity) {
      for (unsigned i = 1; i < kCapacity; ++i)
        items_[i - 1] = items_[i];
      --count_;
    }
    items_[count_++] = page;
  }

  bool Pop(uint16_t *page) {
    if (count_ == 0 || !page)
      return false;
    *page = items_[--count_];
    return true;
  }

  bool Empty() const { return count_ == 0; }
  unsigned Size() const { return count_; }
  void Clear() { count_ = 0; }

private:
  uint16_t items_[kCapacity];
  unsigned count_;
};

} // namespace reader
