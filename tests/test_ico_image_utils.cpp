// ICO decoding: parser, DIB depths, mask/alpha, ordering, hostile input and
// the end-to-end path through DecodeImageToCoverThumb. Expected pixels are
// built here from logical colours, never by calling the production decoder.
#include "book/book.h"
#include "book/cover_layout_constants.h"
#include "shared/cover_decode_utils.h"
#include "shared/ico_image_utils.h"
#include "test_assert.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

typedef std::vector<unsigned char> Bytes;

struct Pix {
  unsigned char r, g, b, a;
};

struct Spec {
  int w, h, bpp;
  std::vector<Pix> palette;      // bpp <= 8
  std::vector<int> index;        // bpp <= 8, top-down
  std::vector<Pix> px;           // bpp 24/32, top-down
  std::vector<bool> transparent; // AND mask, top-down
  bool omit_mask;
  Spec() : w(0), h(0), bpp(0), omit_mask(false) {}
};

unsigned g_seed = 12345;
unsigned Rand() {
  g_seed = g_seed * 1103515245u + 12345u;
  return (g_seed >> 16) & 0x7fff;
}

void Put16(Bytes *b, unsigned v) {
  b->push_back((unsigned char)(v & 255));
  b->push_back((unsigned char)((v >> 8) & 255));
}
void Put32(Bytes *b, uint32_t v) {
  Put16(b, v & 0xffff);
  Put16(b, v >> 16);
}
void Set32(Bytes *b, size_t at, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    (*b)[at + i] = (unsigned char)(v >> (8 * i));
}

Bytes BuildDib(const Spec &s) {
  Bytes d;
  Put32(&d, 40);
  Put32(&d, (uint32_t)s.w);
  Put32(&d, (uint32_t)(s.h * 2));
  Put16(&d, 1);
  Put16(&d, (unsigned)s.bpp);
  Put32(&d, 0);
  Put32(&d, 0);
  Put32(&d, 0);
  Put32(&d, 0);
  Put32(&d, s.bpp <= 8 ? (uint32_t)s.palette.size() : 0);
  Put32(&d, 0);
  for (size_t i = 0; s.bpp <= 8 && i < s.palette.size(); ++i) {
    d.push_back(s.palette[i].b);
    d.push_back(s.palette[i].g);
    d.push_back(s.palette[i].r);
    d.push_back(0);
  }
  for (int row = 0; row < s.h; ++row) {
    const int y = s.h - 1 - row;
    Bytes line;
    if (s.bpp <= 8) {
      const int per = 8 / s.bpp;
      for (int x = 0; x < s.w; x += per) {
        unsigned byte = 0;
        for (int k = 0; k < per; ++k) {
          const int v = x + k < s.w ? s.index[(size_t)y * s.w + x + k] : 0;
          byte |= (unsigned)v << (8 - s.bpp * (k + 1));
        }
        line.push_back((unsigned char)byte);
      }
    } else {
      for (int x = 0; x < s.w; ++x) {
        const Pix &p = s.px[(size_t)y * s.w + x];
        line.push_back(p.b);
        line.push_back(p.g);
        line.push_back(p.r);
        if (s.bpp == 32)
          line.push_back(p.a);
      }
    }
    while (line.size() % 4)
      line.push_back(0);
    d.insert(d.end(), line.begin(), line.end());
  }
  if (!s.omit_mask) {
    for (int row = 0; row < s.h; ++row) {
      const int y = s.h - 1 - row;
      Bytes line;
      for (int x = 0; x < s.w; x += 8) {
        unsigned byte = 0;
        for (int k = 0; k < 8; ++k)
          if (x + k < s.w && s.transparent[(size_t)y * s.w + x + k])
            byte |= 0x80u >> k;
        line.push_back((unsigned char)byte);
      }
      while (line.size() % 4)
        line.push_back(0);
      d.insert(d.end(), line.begin(), line.end());
    }
  }
  return d;
}

unsigned Blend(unsigned c, unsigned a) { return (c * a + 255 * (255 - a) + 127) / 255; }

Bytes Expected(const Spec &s) {
  bool any_alpha = false;
  if (s.bpp == 32)
    for (size_t i = 0; i < s.px.size(); ++i)
      any_alpha = any_alpha || s.px[i].a != 0;
  Bytes out;
  for (int i = 0; i < s.w * s.h; ++i) {
    Pix p = s.bpp <= 8 ? s.palette[(size_t)s.index[(size_t)i]] : s.px[(size_t)i];
    unsigned a = 255;
    if (s.bpp == 32 && any_alpha)
      a = p.a;
    else if (!s.omit_mask && s.transparent[(size_t)i])
      a = 0;
    out.push_back((unsigned char)Blend(p.r, a));
    out.push_back((unsigned char)Blend(p.g, a));
    out.push_back((unsigned char)Blend(p.b, a));
  }
  return out;
}

Pix RandPix() {
  Pix p;
  p.r = (unsigned char)Rand();
  p.g = (unsigned char)Rand();
  p.b = (unsigned char)Rand();
  p.a = 255;
  return p;
}

// mode: 0 random alpha incl. extremes, 1 all-zero alpha (32 bpp)
Spec MakeSpec(int w, int h, int bpp, int alpha_mode = 0, bool mask_random = true) {
  Spec s;
  s.w = w;
  s.h = h;
  s.bpp = bpp;
  if (bpp <= 8) {
    const int n = bpp == 8 ? 37 : (1 << bpp);
    for (int i = 0; i < n; ++i)
      s.palette.push_back(RandPix());
    for (int i = 0; i < w * h; ++i)
      s.index.push_back((int)(Rand() % (unsigned)n));
  } else {
    const unsigned alphas[] = {0, 255, 128, 1, 254};
    for (int i = 0; i < w * h; ++i) {
      Pix p = RandPix();
      p.a = bpp == 32 && alpha_mode == 0 ? (unsigned char)alphas[Rand() % 5]
                                          : (bpp == 32 ? 0 : 255);
      if (bpp == 32 && alpha_mode == 0 && i == 0)
        p.a = 200; // guarantees a non-zero alpha channel
      s.px.push_back(p);
    }
  }
  for (int i = 0; i < w * h; ++i)
    s.transparent.push_back(mask_random && (Rand() & 1));
  return s;
}

struct IcoPart {
  int w, h, bpp; // directory fields; w/h 0 means 256
  Bytes payload;
};

Bytes BuildIco(const std::vector<IcoPart> &parts) {
  Bytes b;
  Put16(&b, 0);
  Put16(&b, 1);
  Put16(&b, (unsigned)parts.size());
  size_t offset = 6 + 16 * parts.size();
  for (size_t i = 0; i < parts.size(); ++i) {
    b.push_back((unsigned char)parts[i].w);
    b.push_back((unsigned char)parts[i].h);
    b.push_back(0);
    b.push_back(0);
    Put16(&b, 1);
    Put16(&b, (unsigned)parts[i].bpp);
    Put32(&b, (uint32_t)parts[i].payload.size());
    Put32(&b, (uint32_t)offset);
    offset += parts[i].payload.size();
  }
  for (size_t i = 0; i < parts.size(); ++i)
    b.insert(b.end(), parts[i].payload.begin(), parts[i].payload.end());
  return b;
}

uint32_t Crc32(const unsigned char *p, size_t n) {
  uint32_t c = 0xffffffffu;
  for (size_t i = 0; i < n; ++i) {
    c ^= p[i];
    for (int k = 0; k < 8; ++k)
      c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
  }
  return ~c;
}

void PngChunk(Bytes *png, const char *type, const Bytes &data) {
  Bytes body(type, type + 4);
  body.insert(body.end(), data.begin(), data.end());
  Bytes len;
  len.push_back((unsigned char)(data.size() >> 24));
  len.push_back((unsigned char)(data.size() >> 16));
  len.push_back((unsigned char)(data.size() >> 8));
  len.push_back((unsigned char)data.size());
  png->insert(png->end(), len.begin(), len.end());
  png->insert(png->end(), body.begin(), body.end());
  const uint32_t crc = Crc32(&body[0], body.size());
  for (int s = 24; s >= 0; s -= 8)
    png->push_back((unsigned char)(crc >> s));
}

// Small RGB8 PNG using a stored deflate block (no compressor needed).
Bytes BuildPng(int w, int h, const Bytes &rgb) {
  Bytes raw;
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), rgb.begin() + (size_t)y * w * 3,
               rgb.begin() + (size_t)(y + 1) * w * 3);
  }
  Bytes z;
  z.push_back(0x78);
  z.push_back(0x01);
  z.push_back(1);
  Put16(&z, (unsigned)raw.size());
  Put16(&z, (unsigned)~raw.size() & 0xffff);
  z.insert(z.end(), raw.begin(), raw.end());
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < raw.size(); ++i) {
    a = (a + raw[i]) % 65521;
    b = (b + a) % 65521;
  }
  const uint32_t adler = (b << 16) | a;
  for (int s = 24; s >= 0; s -= 8)
    z.push_back((unsigned char)(adler >> s));
  Bytes png;
  const unsigned char sig[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  png.insert(png.end(), sig, sig + 8);
  Bytes ihdr;
  for (int s = 24; s >= 0; s -= 8)
    ihdr.push_back((unsigned char)((unsigned)w >> s));
  for (int s = 24; s >= 0; s -= 8)
    ihdr.push_back((unsigned char)((unsigned)h >> s));
  ihdr.push_back(8);
  ihdr.push_back(2);
  ihdr.push_back(0);
  ihdr.push_back(0);
  ihdr.push_back(0);
  PngChunk(&png, "IHDR", ihdr);
  PngChunk(&png, "IDAT", z);
  PngChunk(&png, "IEND", Bytes());
  return png;
}

uint16_t Pack565(unsigned r, unsigned g, unsigned b) {
  return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

Bytes SolidRgb(int w, int h, Pix p) {
  Bytes v;
  for (int i = 0; i < w * h; ++i) {
    v.push_back(p.r);
    v.push_back(p.g);
    v.push_back(p.b);
  }
  return v;
}

Spec Solid(int w, int h, int bpp, Pix p) {
  Spec s = MakeSpec(w, h, bpp, 0, false);
  for (size_t i = 0; i < s.px.size(); ++i)
    s.px[i] = p;
  if (bpp <= 8) {
    s.palette.assign(1, p);
    s.index.assign((size_t)w * h, 0);
  }
  return s;
}

const unsigned char *Data(const Bytes &b) { return b.empty() ? (const unsigned char *)"" : &b[0]; }

void CheckDib(const char *label, const Spec &s) {
  const Bytes dib = BuildDib(s);
  ico_image_utils::Entry e = {s.w, s.h, s.bpp, 0, dib.size()};
  int w = 0, h = 0;
  unsigned char *rgb = ico_image_utils::DecodeDib(Data(dib), dib.size(), e, &w, &h);
  test::ExpectTrue(label, rgb != NULL);
  if (!rgb)
    return;
  test::ExpectEq(label, w, s.w);
  test::ExpectEq(label, h, s.h);
  const Bytes want = Expected(s);
  bool same = want.size() == (size_t)w * h * 3 &&
              std::memcmp(rgb, &want[0], want.size()) == 0;
  delete[] rgb;
  test::ExpectTrue(label, same);
}

void TestDibDepths() {
  const int sizes[][2] = {{1, 1}, {5, 3}, {9, 7}, {16, 16}, {33, 2}, {256, 256}};
  const int depths[] = {1, 4, 8, 24, 32};
  for (size_t d = 0; d < 5; ++d)
    for (size_t z = 0; z < 6; ++z) {
      const std::string label = std::to_string(depths[d]) + "bpp " +
                                std::to_string(sizes[z][0]) + "x" +
                                std::to_string(sizes[z][1]);
      CheckDib(label.c_str(), MakeSpec(sizes[z][0], sizes[z][1], depths[d]));
    }
  // All-zero alpha at 32 bpp: the AND mask decides.
  CheckDib("32bpp zero alpha uses mask", MakeSpec(8, 6, 32, 1, true));
  CheckDib("32bpp zero alpha, empty mask is opaque", MakeSpec(8, 6, 32, 1, false));
  // Real alpha beats a contradicting mask.
  Spec s = MakeSpec(7, 5, 32, 0, true);
  CheckDib("32bpp alpha ignores mask", s);
  // 32 bpp icons may omit the mask entirely.
  s.omit_mask = true;
  CheckDib("32bpp without mask", s);
  // 1 bpp with a two-colour palette and a transparent corner.
  Spec t = MakeSpec(10, 4, 1, 0, false);
  t.transparent[0] = true;
  CheckDib("1bpp transparent corner", t);
}

void TestMaskRequiredBelow32() {
  Spec s = MakeSpec(8, 8, 24, 0, true);
  s.omit_mask = true;
  const Bytes dib = BuildDib(s);
  ico_image_utils::Entry e = {8, 8, 24, 0, dib.size()};
  int w, h;
  test::ExpectTrue("24bpp without mask is rejected",
                   ico_image_utils::DecodeDib(Data(dib), dib.size(), e, &w, &h) == NULL);
}

Bytes GoodIco8() {
  std::vector<IcoPart> parts(1);
  Spec s = MakeSpec(8, 8, 8);
  parts[0].w = 8;
  parts[0].h = 8;
  parts[0].bpp = 8;
  parts[0].payload = BuildDib(s);
  return BuildIco(parts);
}

struct Result {
  bool ok;
  bool preserved;
  Book *book;
};

bool Decode(const Bytes &ico, int max_dim, Book *book) {
  return cover_decode_utils::DecodeImageToCoverThumb(book, Data(ico), ico.size(), max_dim);
}

// Decodes into a book that already holds a cover; on failure it must remain.
bool DecodeKeepsPrevious(const Bytes &ico, int max_dim = 2048) {
  Book book;
  book.coverPixels = new u16[1];
  book.coverPixels[0] = 0x1234;
  book.coverWidth = book.coverHeight = 1;
  u16 *before = book.coverPixels;
  const bool ok = Decode(ico, max_dim, &book);
  if (!ok)
    test::ExpectTrue("failure preserves previous cover",
                     book.coverPixels == before && before[0] == 0x1234 &&
                         book.coverWidth == 1 && book.coverHeight == 1);
  return ok;
}

void TestEndToEnd() {
  Spec s = MakeSpec(16, 16, 32);
  std::vector<IcoPart> parts(1);
  parts[0].w = parts[0].h = 16;
  parts[0].bpp = 32;
  parts[0].payload = BuildDib(s);
  Bytes ico = BuildIco(parts);
  Book book;
  test::ExpectTrue("16x16 ico decodes", Decode(ico, 2048, &book));
  test::ExpectEq("width", book.coverWidth, 16);
  test::ExpectEq("height", book.coverHeight, 16);
  const Bytes want = Expected(s);
  bool same = book.coverPixels != NULL;
  for (int i = 0; same && i < 256; ++i)
    same = book.coverPixels[i] ==
           Pack565(want[(size_t)i * 3], want[(size_t)i * 3 + 1], want[(size_t)i * 3 + 2]);
  test::ExpectTrue("16x16 pixels match independent composition", same);

  // 256x256 is reduced into the thumbnail box with aspect preserved.
  const Pix teal = {10, 160, 200, 255};
  parts[0].w = parts[0].h = 0;
  parts[0].payload = BuildDib(Solid(256, 256, 24, teal));
  Book big;
  test::ExpectTrue("256x256 ico decodes", Decode(BuildIco(parts), 2048, &big));
  test::ExpectEq("scaled width", big.coverWidth, cover_layout::kBrowserCoverThumbWidth);
  test::ExpectEq("scaled height", big.coverHeight, cover_layout::kBrowserCoverThumbWidth);
  same = true;
  for (int i = 0; i < big.coverWidth * big.coverHeight; ++i)
    same = same && big.coverPixels[i] == Pack565(teal.r, teal.g, teal.b);
  test::ExpectTrue("scaled solid colour intact", same);

  // A decode replaces the previous cover.
  test::ExpectTrue("second decode into same book", Decode(ico, 2048, &big));
  test::ExpectEq("replaced width", big.coverWidth, 16);

  // Non-square icons keep their aspect.
  Spec wide = Solid(40, 10, 24, teal);
  parts[0].w = 40;
  parts[0].h = 10;
  parts[0].payload = BuildDib(wide);
  Book wb;
  test::ExpectTrue("wide ico decodes", Decode(BuildIco(parts), 2048, &wb));
  test::ExpectEq("wide width", wb.coverWidth, 40);
  test::ExpectEq("wide height", wb.coverHeight, 10);
}

void TestEmbeddedPng() {
  Bytes rgb;
  for (int i = 0; i < 16; ++i) {
    rgb.push_back((unsigned char)(i * 16));
    rgb.push_back((unsigned char)(255 - i * 16));
    rgb.push_back((unsigned char)(i * 7));
  }
  std::vector<IcoPart> parts(1);
  parts[0].w = parts[0].h = 4;
  parts[0].bpp = 32;
  parts[0].payload = BuildPng(4, 4, rgb);
  Book book;
  test::ExpectTrue("png entry decodes", Decode(BuildIco(parts), 2048, &book));
  test::ExpectEq("png width", book.coverWidth, 4);
  test::ExpectEq("png height", book.coverHeight, 4);
  bool same = true;
  for (int i = 0; i < 16; ++i)
    same = same && book.coverPixels[i] == Pack565(rgb[(size_t)i * 3], rgb[(size_t)i * 3 + 1],
                                                    rgb[(size_t)i * 3 + 2]);
  test::ExpectTrue("png pixels", same);

  // A PNG payload is never treated as another ICO: an ICO inside an ICO fails.
  std::vector<IcoPart> inner(1);
  inner[0] = parts[0];
  inner[0].payload = GoodIco8();
  test::ExpectFalse("ico inside ico is rejected", DecodeKeepsPrevious(BuildIco(inner)));
  // A corrupt PNG payload fails cleanly.
  parts[0].payload.resize(parts[0].payload.size() - 20);
  test::ExpectFalse("truncated png entry fails", DecodeKeepsPrevious(BuildIco(parts)));
}

void TestOrderingAndFallback() {
  const Pix red = {255, 0, 0, 255}, blue = {0, 0, 255, 255}, green = {0, 255, 0, 255};
  std::vector<IcoPart> parts(4);
  parts[0].w = parts[0].h = 16;
  parts[0].bpp = 24;
  parts[0].payload = BuildDib(Solid(16, 16, 24, red));
  parts[1].w = parts[1].h = 32;
  parts[1].bpp = 8;
  parts[1].payload = BuildDib(Solid(32, 32, 8, green));
  parts[2].w = parts[2].h = 32;
  parts[2].bpp = 32;
  parts[2].payload = BuildDib(Solid(32, 32, 32, blue));
  parts[3].w = parts[3].h = 8;
  parts[3].bpp = 32;
  parts[3].payload = BuildDib(Solid(8, 8, 32, red));
  Bytes ico = BuildIco(parts);
  std::vector<ico_image_utils::Entry> entries;
  test::ExpectEqU("four entries", (unsigned)ico_image_utils::ParseDirectory(Data(ico), ico.size(), &entries), 4u);
  test::ExpectTrue("largest area then bpp first", entries[0].width == 32 && entries[0].bpp == 32);
  test::ExpectTrue("then lower bpp at same area", entries[1].width == 32 && entries[1].bpp == 8);
  test::ExpectTrue("then 16x16", entries[2].width == 16);
  test::ExpectTrue("smallest last", entries[3].width == 8);
  Book book;
  test::ExpectTrue("decodes", Decode(ico, 2048, &book));
  test::ExpectEq("best entry is 32x32", book.coverWidth, 32);
  // Solid() gives px alpha 255, so blue shows through.
  test::ExpectTrue("best entry colour", book.coverPixels[0] == Pack565(0, 0, 255));

  // Corrupt the best entry's DIB header: the next one is used.
  const size_t best_off = entries[0].offset;
  Bytes bad = ico;
  Set32(&bad, best_off, 12); // biSize no longer 40
  Book fb;
  test::ExpectTrue("falls back after corrupt best entry", Decode(bad, 2048, &fb));
  test::ExpectEq("fallback is the 8bpp 32x32", fb.coverWidth, 32);
  test::ExpectTrue("fallback colour", fb.coverPixels[0] == Pack565(0, 255, 0));

  // max_dimension skips entries that are too large.
  Book capped;
  test::ExpectTrue("max_dimension picks a smaller entry", Decode(ico, 16, &capped));
  test::ExpectEq("capped width", capped.coverWidth, 16);
  test::ExpectFalse("nothing small enough", DecodeKeepsPrevious(ico, 4));
  Book unlimited;
  test::ExpectTrue("max_dimension 0 means no cap", Decode(ico, 0, &unlimited));
}

void TestTruncation() {
  Bytes rgb = SolidRgb(4, 4, (Pix){10, 20, 30, 255});
  std::vector<IcoPart> parts(3);
  parts[0].w = parts[0].h = 4;
  parts[0].bpp = 32;
  parts[0].payload = BuildPng(4, 4, rgb);
  parts[1].w = parts[1].h = 8;
  parts[1].bpp = 32;
  parts[1].payload = BuildDib(MakeSpec(8, 8, 32));
  parts[2].w = parts[2].h = 5;
  parts[2].bpp = 4;
  parts[2].payload = BuildDib(MakeSpec(5, 5, 4));
  const Bytes ico = BuildIco(parts);
  for (size_t len = 0; len <= ico.size(); ++len) {
    Bytes cut(ico.begin(), ico.begin() + len);
    const bool ok = DecodeKeepsPrevious(cut);
    if (len < 6 + 16 * 3)
      test::ExpectFalse("truncated directory fails", ok);
    if (len == ico.size())
      test::ExpectTrue("complete file decodes", ok);
    std::vector<ico_image_utils::Entry> e;
    ico_image_utils::ParseDirectory(Data(cut), cut.size(), &e);
    for (size_t i = 0; i < e.size(); ++i) {
      test::ExpectTrue("entry stays inside data",
                       e[i].offset <= cut.size() && e[i].size <= cut.size() - e[i].offset);
      int w, h;
      delete[] ico_image_utils::DecodeDib(Data(cut), cut.size(), e[i], &w, &h);
    }
    // Hand a DIB a window that stops short at every length too.
    const Bytes &dib = parts[1].payload;
    if (len <= dib.size()) {
      ico_image_utils::Entry de = {8, 8, 32, 0, len};
      int w, h;
      unsigned char *p = ico_image_utils::DecodeDib(Data(dib), len, de, &w, &h);
      if (len < 40 + 8 * 8 * 4)
        test::ExpectTrue("short DIB pixel data is rejected", p == NULL);
      delete[] p;
    }
  }
}

void TestHostileHeaders() {
  const Bytes good = GoodIco8();
  test::ExpectTrue("baseline decodes", DecodeKeepsPrevious(good));
  const size_t dir = 6, dib = 22;
  struct Case {
    const char *name;
    size_t at;
    uint32_t value;
    int bytes;
  };
  const Case cases[] = {
      {"reserved nonzero", 0, 1, 2},
      {"cursor type", 2, 2, 2},
      {"type zero", 2, 0, 2},
      {"zero entries", 4, 0, 2},
      {"huge entry count", 4, 65535, 2},
      {"offset far past end", dir + 12, 0xfffffff0u, 4},
      {"offset zero", dir + 12, 0, 4},
      {"offset inside directory", dir + 12, 4, 4},
      {"size huge", dir + 8, 0xffffffffu, 4},
      {"offset+size overflows 32 bits", dir + 8, 0xffffff00u, 4},
      {"size zero", dir + 8, 0, 4},
      {"size under header", dir + 8, 39, 4},
      {"biSize 12", dib, 12, 4},
      {"biSize 124", dib, 124, 4},
      {"width zero", dib + 4, 0, 4},
      {"width 257", dib + 4, 257, 4},
      {"width huge", dib + 4, 0x7fffffffu, 4},
      {"width negative", dib + 4, 0xfffffff8u, 4},
      {"height zero", dib + 8, 0, 4},
      {"height odd", dib + 8, 17, 4},
      {"height 514", dib + 8, 514, 4},
      {"height huge", dib + 8, 0x7ffffffeu, 4},
      {"height negative (top-down)", dib + 8, 0xfffffff0u, 4},
      {"bpp 16", dib + 14, 16, 2},
      {"bpp 2", dib + 14, 2, 2},
      {"bpp 0", dib + 14, 0, 2},
      {"bpp 65535", dib + 14, 0xffff, 2},
      {"RLE8", dib + 16, 1, 4},
      {"bitfields", dib + 16, 3, 4},
      {"png compression", dib + 16, 0x474e5089u, 4},
      {"palette count 256+1", dib + 32, 257, 4},
      {"palette count huge", dib + 32, 0xffffffffu, 4},
      {"palette count beyond data", dib + 32, 256, 4},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    Bytes bad = good;
    if (cases[i].bytes == 2) {
      bad[cases[i].at] = (unsigned char)cases[i].value;
      bad[cases[i].at + 1] = (unsigned char)(cases[i].value >> 8);
    } else {
      Set32(&bad, cases[i].at, cases[i].value);
    }
    test::ExpectFalse(cases[i].name, DecodeKeepsPrevious(bad));
  }
  // Palette index beyond the palette must not read out of bounds.
  Spec s = MakeSpec(8, 8, 8, 0, false);
  s.index[3] = 200; // palette has 37 entries
  std::vector<IcoPart> parts(1);
  parts[0].w = parts[0].h = 8;
  parts[0].bpp = 8;
  parts[0].payload = BuildDib(s);
  test::ExpectFalse("index beyond palette", DecodeKeepsPrevious(BuildIco(parts)));
  // Header claims 256x256 but carries a few bytes only: no huge allocation.
  Bytes tiny = good;
  Set32(&tiny, dib + 4, 256);
  Set32(&tiny, dib + 8, 512);
  test::ExpectFalse("declared size larger than data", DecodeKeepsPrevious(tiny));
  // Not an ICO at all.
  const unsigned char junk[] = {0, 0, 1, 0, 1, 0};
  Book book;
  test::ExpectFalse("header only", cover_decode_utils::DecodeImageToCoverThumb(&book, junk, sizeof junk));
  test::ExpectFalse("null data", cover_decode_utils::DecodeImageToCoverThumb(&book, NULL, 10));
}

void TestIsIco() {
  const Bytes good = GoodIco8();
  test::ExpectTrue("valid ico", ico_image_utils::IsIco(Data(good), good.size()));
  test::ExpectFalse("empty", ico_image_utils::IsIco(Data(good), 0));
  test::ExpectFalse("short", ico_image_utils::IsIco(Data(good), 5));
  test::ExpectFalse("directory cut", ico_image_utils::IsIco(Data(good), 6 + 15));
  const unsigned char png[] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
  test::ExpectFalse("png is not ico", ico_image_utils::IsIco(png, sizeof png));
  test::ExpectTrue("png signature", ico_image_utils::HasPngSignature(png, sizeof png));
  test::ExpectFalse("png signature short", ico_image_utils::HasPngSignature(png, 7));
}

} // namespace

int main() {
  TestIsIco();
  TestDibDepths();
  TestMaskRequiredBelow32();
  TestEndToEnd();
  TestEmbeddedPng();
  TestOrderingAndFallback();
  TestTruncation();
  TestHostileHeaders();
  puts("PASS: ico image decoding");
  return 0;
}
