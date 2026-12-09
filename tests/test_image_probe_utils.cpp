#include "formats/common/image_probe_utils.h"
#include "stb_image.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifndef TEST_FIXTURES_DIR
#define TEST_FIXTURES_DIR "tests/fixtures"
#endif

namespace {

typedef std::vector<unsigned char> Blob;

void Check(const char *label, bool ok) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", label);
    std::exit(1);
  }
}

struct Source {
  const Blob *data;
  size_t pos;
};

int ReadFromBlob(void *ctx, unsigned char *dst, unsigned int n) {
  Source *s = (Source *)ctx;
  const size_t left = s->data->size() - s->pos;
  const size_t take = n < left ? n : left;
  memcpy(dst, s->data->data() + s->pos, take);
  s->pos += take;
  return (int)take;
}

int FailingRead(void *, unsigned char *, unsigned int) { return -1; }

Blob ReadFile(const std::string &name) {
  Blob out;
  FILE *f = fopen((std::string(TEST_FIXTURES_DIR) + "/" + name).c_str(), "rb");
  Check(("fixture " + name).c_str(), f != NULL);
  unsigned char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    out.insert(out.end(), buf, buf + n);
  fclose(f);
  return out;
}

// Probes `data`, checks the dimensions equal a whole-file stbi_info and that
// the bytes consumed stay within [min_read, max_read].
void Probe(const char *label, const Blob &data, size_t max_read,
           size_t min_read = 0) {
  int fw = 0, fh = 0, fc = 0;
  Check(label, stbi_info_from_memory(data.data(), (int)data.size(), &fw, &fh,
                                     &fc) != 0);
  Source src = {&data, 0};
  image_memory::Bytes prefix;
  Check(label, image_probe_utils::ReadUntilImageInfo(
                   ReadFromBlob, &src, data.size(), 64 * 1024, &prefix));
  int w = 0, h = 0, c = 0;
  Check(label, stbi_info_from_memory(prefix.data(), (int)prefix.size(), &w, &h,
                                     &c) != 0);
  Check(label, w == fw && h == fh && w > 0 && h > 0);
  if (src.pos > max_read || src.pos < min_read)
    fprintf(stderr, "%s: read %zu bytes\n", label, src.pos);
  Check(label, src.pos <= max_read);
  Check(label, src.pos >= min_read);
  Check(label, prefix.size() == src.pos);
}

void PutBE32(Blob *b, unsigned v) {
  for (int i = 3; i >= 0; --i)
    b->push_back((unsigned char)(v >> (8 * i)));
}

} // namespace

int main() {
  const Blob tail(200 * 1024, 0);

  // JPEG: baseline and progressive, followed by 200 KiB of payload.
  const char *jpegs[] = {"jpeg-scan/baseline-color.jpg",
                         "jpeg-scan/progressive-color.jpg",
                         "jpeg-scan/progressive-gray.jpg",
                         "jpeg-scan/progressive-444-restart.jpg"};
  for (const char *name : jpegs) {
    Blob jpeg = ReadFile(name);
    jpeg.insert(jpeg.end(), tail.begin(), tail.end());
    Probe(name, jpeg, 4096);

    // The same image behind a 30000 byte comment: SOF lies past the first
    // steps, so the probe has to grow, but stays within 64 KiB.
    Blob padded(jpeg.begin(), jpeg.begin() + 2);
    padded.push_back(0xFF);
    padded.push_back(0xFE);
    padded.push_back((30000 + 2) >> 8);
    padded.push_back((30000 + 2) & 0xFF);
    padded.insert(padded.end(), 30000, 'x');
    padded.insert(padded.end(), jpeg.begin() + 2, jpeg.end());
    Probe((std::string("padded ") + name).c_str(), padded, 64 * 1024,
          16 * 1024 + 1);
  }

  // PNG: signature + IHDR, then a large unrelated payload.
  {
    Blob png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    PutBE32(&png, 13);
    png.insert(png.end(), {'I', 'H', 'D', 'R'});
    PutBE32(&png, 321);
    PutBE32(&png, 123);
    png.insert(png.end(), {8, 2, 0, 0, 0});
    PutBE32(&png, 0); // CRC is not checked by the info path
    PutBE32(&png, (unsigned)tail.size()); // the header scan stops at IDAT
    png.insert(png.end(), {'I', 'D', 'A', 'T'});
    png.insert(png.end(), tail.begin(), tail.end());
    Probe("png", png, 4096);
  }

  // GIF: header + logical screen descriptor.
  {
    Blob gif = {'G', 'I', 'F', '8', '9', 'a', 200, 0, 100, 0, 0, 0, 0};
    gif.insert(gif.end(), tail.begin(), tail.end());
    Probe("gif", gif, 4096);
  }

  // Not an image: bounded by the cap.
  {
    Blob junk(200 * 1024, 'z');
    Source src = {&junk, 0};
    image_memory::Bytes prefix;
    Check("junk read", image_probe_utils::ReadUntilImageInfo(
                           ReadFromBlob, &src, junk.size(), 64 * 1024, &prefix));
    Check("junk capped at 64 KiB", src.pos == 64 * 1024);
  }

  // Read errors are reported.
  {
    Blob some(10, 0);
    Source src = {&some, 0};
    image_memory::Bytes prefix;
    Check("error read", !image_probe_utils::ReadUntilImageInfo(
                            FailingRead, &src, 100, 64 * 1024, &prefix));
  }
  printf("PASS: image probe\n");
  return 0;
}
