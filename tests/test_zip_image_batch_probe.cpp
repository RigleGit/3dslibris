#include "formats/common/image_probe_utils.h"
#include "formats/common/zip_image_batch_probe.h"
#include "minizip/unzip.h"
#include "stb_image.h"

#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_fail = 0;
void Check(const std::string &label, bool ok) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", label.c_str());
    g_fail++;
  }
}

struct ZipCtx { unzFile uf; };

// Per-entry reference: what Book::EnsureInlineImageMetadata does without the
// batch (prefix probe, SVG-looking payloads left to the slow path).
bool ReferenceProbe(unzFile uf, const char *name, int *w, int *h) {
  if (unzLocateFile(uf, name, 2) != UNZ_OK || unzOpenCurrentFile(uf) != UNZ_OK)
    return false;
  unz_file_info fi;
  if (unzGetCurrentFileInfo(uf, &fi, NULL, 0, NULL, 0, NULL, 0) != UNZ_OK ||
      fi.uncompressed_size == 0 || fi.uncompressed_size > 4u * 1024 * 1024) {
    unzCloseCurrentFile(uf);
    return false;
  }
  ZipCtx ctx = {uf};
  image_memory::Bytes buf;
  const bool ok = image_probe_utils::ReadUntilImageInfo(
      [](void *c, unsigned char *dst, unsigned n) -> int {
        return unzReadCurrentFile(((ZipCtx *)c)->uf, dst, n);
      },
      &ctx, fi.uncompressed_size, 64 * 1024, &buf);
  unzCloseCurrentFile(uf);
  if (!ok)
    return false;
  int c = 0;
  if (stbi_info_from_memory(buf.data(), (int)buf.size(), w, h, &c) == 0 ||
      *w <= 0 || *h <= 0)
    return false;
  std::string head((const char *)buf.data(), buf.size() < 512 ? buf.size() : 512);
  for (size_t i = 0; i < head.size(); ++i)
    head[i] = (char)tolower((unsigned char)head[i]);
  return head.find("<svg") == std::string::npos;
}

struct CountCtx { FILE *fp; unsigned calls; };
int CountingRead(void *c, uint32_t off, unsigned char *dst, unsigned n) {
  CountCtx *cc = (CountCtx *)c;
  cc->calls++;
  return zip_image_batch::ReadAtFile(cc->fp, off, dst, n);
}

int ZeroRead(void *, uint32_t, unsigned char *d, unsigned n) {
  memset(d, 0, n);
  return (int)n;
}

double NowMs() {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2)
    return 2;
  const bool bench = argc > 2;
  FILE *fp = fopen(argv[1], "rb");
  if (!fp)
    return 2;
  fseek(fp, 0, SEEK_END);
  const uint32_t size = (uint32_t)ftell(fp);

  CountCtx cc = {fp, 0};
  zip_image_batch::DimMap dims;
  zip_image_batch::Stats st;
  double t0 = NowMs();
  Check("batch ok", zip_image_batch::ProbeArchive(CountingRead, &cc, size,
                                                  256 * 1024, 8, &dims, &st));
  const double batch_ms = NowMs() - t0;
  fclose(fp);
  printf("batch entries=%u sized=%u bytes_read=%u reads=%u calls=%u ms=%.2f archive=%u\n",
         st.entries, st.sized, st.bytes_read, st.reads, cc.calls, batch_ms, size);

  unzFile uf = unzOpen(argv[1]);
  Check("unzOpen", uf != NULL);
  char name[1024];
  unz_file_info fi;
  std::vector<std::string> names;
  for (int rc = unzGoToFirstFile(uf); rc == UNZ_OK; rc = unzGoToNextFile(uf)) {
    if (unzGetCurrentFileInfo(uf, &fi, name, sizeof(name), NULL, 0, NULL, 0) ==
            UNZ_OK &&
        zip_image_batch::IsProbeableImageName(name))
      names.push_back(name);
  }
  t0 = NowMs();
  std::vector<int> rw(names.size()), rh(names.size());
  std::vector<char> rok(names.size());
  for (size_t i = 0; i < names.size(); ++i)
    rok[i] = ReferenceProbe(uf, names[i].c_str(), &rw[i], &rh[i]);
  const double ref_ms = NowMs() - t0;
  unsigned compared = 0, fell_back = 0, ref_sized = 0;
  for (size_t i = 0; i < names.size(); ++i) {
    zip_image_batch::DimMap::const_iterator it =
        dims.find(zip_image_batch::NormalizeKey(names[i]));
    if (rok[i])
      ref_sized++;
    if (it != dims.end()) {
      compared++;
      Check(names[i] + ": batch sized but reference did not", rok[i]);
      if (rok[i])
        Check(names[i] + ": dimensions differ",
              it->second.width == rw[i] && it->second.height == rh[i]);
    } else {
      fell_back++;
      if (!bench)
        printf("fallback: %s (reference %s)\n", names[i].c_str(),
               rok[i] ? "sizes it" : "fails too");
    }
  }
  unzClose(uf);
  printf("per-entry reference ms=%.2f ref_sized=%u compared=%u fell_back=%u\n",
         ref_ms, ref_sized, compared, fell_back);

  if (bench) {
    Check("batch sizes every image the reference sizes", dims.size() == ref_sized);
    return g_fail ? 1 : 0;
  }

  Check("batch sized the bulk", st.sized >= 36);
  Check("few large reads", cc.calls <= 8);
  Check("bytes read bounded by archive", st.bytes_read <= size + 256 * 1024);
  const char *must[] = {"oebps/img/a.gif", "oebps/img/b.gif", "oebps/img/c.jpg",
                        "oebps/img/d.jpeg", "oebps/img/com.jpg",
                        "oebps/img/com_stored.jpg", "oebps/img/big.png",
                        "oebps/img/s00.png", "oebps/img/s01.png"};
  for (size_t i = 0; i < sizeof(must) / sizeof(must[0]); ++i)
    Check(std::string("expected sized: ") + must[i], dims.count(must[i]) == 1);
  const char *must_not[] = {"oebps/img/corrupt.png", "oebps/img/notimage.png",
                            "oebps/img/svgish.png", "oebps/img/far.jpg",
                            "oebps/img/s02.png", "oebps/img/wrap.svg"};
  for (size_t i = 0; i < sizeof(must_not) / sizeof(must_not[0]); ++i)
    Check(std::string("expected fallback: ") + must_not[i],
          dims.count(must_not[i]) == 0);

  fp = fopen(argv[1], "rb");
  zip_image_batch::DimMap none;
  Check("min_entries gate",
        zip_image_batch::ProbeArchive(zip_image_batch::ReadAtFile, fp, size,
                                      256 * 1024, 1000, &none, &st) &&
            none.empty());
  fclose(fp);
  zip_image_batch::DimMap g;
  Check("garbage archive rejected",
        !zip_image_batch::ProbeArchive(ZeroRead, NULL, 100, 65536, 1, &g, &st));

  if (g_fail)
    return 1;
  printf("PASS test_zip_image_batch_probe\n");
  return 0;
}
