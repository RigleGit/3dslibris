// The keys named by the fixed-layout failure panels must be the real ones.
#include "reader/reader_control_scheme.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

typedef unsigned short u16;
enum { TEXT_STYLE_BROWSER };

struct Text {
  std::vector<std::string> lines;
  struct { int bottom = 0; } margin;
  u16 *screentop = nullptr, *screenbottom = nullptr;
  void SetStyle(int) {}
  void SetScreen(u16 *) {}
  void ClearScreen() {}
  void MarkScreenDirty(u16 *) {}
  void SetPen(int, int) {}
  void PrintString(const char *s) { lines.push_back(s); }
};
struct Book {
  bool DrawBottomGradientBackground() { return false; }
};
struct ScopedTextState {
  explicit ScopedTextState(Text *) {}
};

#include "failure_panels.inc"

struct Keys {
  uint32_t a = 1u << 0, b = 1u << 1, x = 1u << 2, y = 1u << 3, l = 1u << 4,
           r = 1u << 5, zl = 1u << 6, zr = 1u << 7, dup = 1u << 8,
           ddown = 1u << 9, dleft = 1u << 10, dright = 1u << 11,
           up = 1u << 12, down = 1u << 13, left = 1u << 14,
           right = 1u << 15, start = 1u << 16, select = 1u << 17;
};

static void CheckPanel(const char *name, const Text &text) {
  bool turn = false, leave = false;
  for (const std::string &line : text.lines) {
    if (line.find("B to") != std::string::npos ||
        line.find("or B") != std::string::npos) {
      fprintf(stderr, "%s: B does not leave: %s\n", name, line.c_str());
      assert(false);
    }
    turn = turn || line == "L/R: turn page";
    leave = leave || line == "START: back to library";
  }
  assert(turn && leave);
}

int main() {
  const Keys keys;
  for (int scheme = 0; scheme < CONTROL_SCHEME_COUNT; ++scheme) {
    for (bool landscape : {false, true}) {
      const ReaderControls c =
          BuildReaderControls((ControlScheme)scheme, landscape, keys);
      assert(c.zoom_out == keys.b && c.back_to_library == keys.start);
      assert((c.fixed_shoulder_next & keys.r) &&
             (c.fixed_shoulder_prev & keys.l));
    }
  }
  Book book;
  Text cbz, djvu, pdf;
  DrawCbzLoadFailure(&book, &cbz, 0, "reason", false);
  CheckPanel("CBZ", cbz);
  DrawCbzLoadFailure(&book, &djvu, 0, "", true);
  CheckPanel("DjVu", djvu);
  DrawMuPdfLoadFailure(&book, &pdf, 0, false);
  CheckPanel("PDF", pdf);
  puts("PASS: fixed-layout failure panels name keys that work");
}
