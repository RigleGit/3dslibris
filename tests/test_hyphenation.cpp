#include "shared/hyphenation.h"

#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "test_assert.h"

using hyphenation::Hyphenator;

static const char *kDir = "sdmc/3ds/3dslibris/hyph";

static std::vector<uint32_t> Decode(const char *s) {
  std::vector<uint32_t> out;
  const unsigned char *p = (const unsigned char *)s;
  while (*p) {
    uint32_t cp;
    int extra;
    if (*p < 0x80) { cp = *p; extra = 0; }
    else if (*p < 0xE0) { cp = *p & 0x1F; extra = 1; }
    else if (*p < 0xF0) { cp = *p & 0x0F; extra = 2; }
    else { cp = *p & 0x07; extra = 3; }
    ++p;
    while (extra-- > 0 && *p) cp = (cp << 6) | (*p++ & 0x3F);
    out.push_back(cp);
  }
  return out;
}

static void AppendUtf8(std::string *s, uint32_t cp) {
  if (cp < 0x80) s->push_back((char)cp);
  else if (cp < 0x800) {
    s->push_back((char)(0xC0 | (cp >> 6)));
    s->push_back((char)(0x80 | (cp & 0x3F)));
  } else {
    s->push_back((char)(0xE0 | (cp >> 12)));
    s->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
    s->push_back((char)(0x80 | (cp & 0x3F)));
  }
}

// Returns the word with '-' inserted at every break.
static std::string Hy(const Hyphenator &h, const char *word) {
  std::vector<uint32_t> cps = Decode(word);
  std::vector<uint8_t> br(cps.size() + 1, 0);
  h.Hyphenate(cps.data(), cps.size(), br.data());
  std::string out;
  for (size_t i = 0; i < cps.size(); ++i) {
    AppendUtf8(&out, cps[i]);
    if (br[i]) out.push_back('-');
  }
  return out;
}

static int g_checks = 0;
static int g_failures = 0;

static void Expect(const Hyphenator &h, const char *word, const char *want) {
  std::string got = Hy(h, word);
  ++g_checks;
  if (got != want) {
    ++g_failures;
    fprintf(stderr, "MISMATCH '%s': expected '%s', got '%s'\n", word, want,
            got.c_str());
  }
}

static bool PathForLanguage(const char *lang, std::string *path) {
  const char *name = hyphenation::PatternNameForLanguage(lang);
  return name && hyphenation::PatternPath(kDir, name, path);
}

static void Load(Hyphenator *h, const char *lang) {
  std::string path;
  if (!PathForLanguage(lang, &path))
    test::Fail(std::string("no pattern for ") + lang);
  if (!h->LoadFile(path.c_str())) test::Fail("cannot load " + path);
}

static void TestLanguageMapping() {
  struct Case { const char *tag; const char *want; };
  const Case cases[] = {
      {"es", "es"},       {"es-ES", "es"},   {"es_MX", "es"},   {"ES", "es"},
      {"en", "en-us"},    {"en-US", "en-us"}, {"en-GB", "en-gb"}, {"en_gb", "en-gb"},
      {"fr", "fr"},       {"fr-CA", "fr"},   {"de", "de"},      {"de-AT", "de"},
      {"it", "it"},       {"pt-BR", "pt"},   {"ca", "ca"},      {"ca-ES", "ca"},
      // ISO 639-2 codes, alone and with a region.
      {"eng", "en-us"},   {"ENG", "en-us"},  {"eng-US", "en-us"}, {"eng-GB", "en-gb"},
      {"spa", "es"},      {"fra", "fr"},     {"fre", "fr"},     {"deu", "de"},
      {"ger", "de"},      {"ita", "it"},     {"por", "pt"},     {"por-BR", "pt"},
      {"cat", "ca"},
      // Three-letter and numeric regions, scripts and variants.
      {"en-GBR", "en-gb"}, {"en-IRL", "en-gb"}, {"en-UK", "en-gb"}, {"en-AU", "en-gb"},
      {"en-CA", "en-us"}, {"en-001", "en-us"}, {"en-Latn-GB", "en-gb"},
      {"es-419", "es"},   {"de-CH-1996", "de"}, {"ca-valencia", "ca"},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    const char *got = hyphenation::PatternNameForLanguage(cases[i].tag);
    ++g_checks;
    if (!got || std::string(got) != cases[i].want)
      test::Fail(std::string("language ") + cases[i].tag + " -> " +
                 (got ? got : "null") + ", wanted " + cases[i].want);
  }
  const char *bad[] = {"", "xx", "zh-Hant", "english", "e", "-", "en1",
                       "und", "UND", "mul", "zxx", "enm", "off"};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    ++g_checks;
    if (hyphenation::PatternNameForLanguage(bad[i]))
      test::Fail(std::string("unexpected mapping for '") + bad[i] + "'");
  }
  std::string p;
  ++g_checks;
  if (!hyphenation::PatternPath("a/b/", "es", &p) || p != "a/b/es.hyb")
    test::Fail("path join: " + p);
  ++g_checks;
  if (hyphenation::PatternPath("a/b/", "", &p))
    test::Fail("an empty pattern name has no path");
}

static bool FakeExists(const char *path, void *ctx) {
  const std::set<std::string> *files = (const std::set<std::string> *)ctx;
  return files->count(path) != 0;
}

static void TestResolvePath() {
  const char *dirs[2] = {"sd/hyph", "romfs:/hyph"};
  std::set<std::string> files;
  std::string out;
  ++g_checks;
  if (hyphenation::ResolvePatternPath(dirs, 2, "es", FakeExists, &files, &out))
    test::Fail("resolved with no files");
  files.insert("romfs:/hyph/es.hyb");
  ++g_checks;
  if (!hyphenation::ResolvePatternPath(dirs, 2, "es", FakeExists, &files, &out) ||
      out != "romfs:/hyph/es.hyb")
    test::Fail("romfs fallback: " + out);
  files.insert("sd/hyph/es.hyb");
  ++g_checks;
  if (!hyphenation::ResolvePatternPath(dirs, 2, "es", FakeExists, &files, &out) ||
      out != "sd/hyph/es.hyb")
    test::Fail("sd precedence: " + out);
  ++g_checks;
  if (hyphenation::ResolvePatternPath(dirs, 2, "xx", FakeExists, &files, &out))
    test::Fail("missing pattern resolved");
}

static void TestEnglish() {
  Hyphenator h;
  Load(&h, "en-US");
  Expect(h, "hyphenation", "hy-phen-ation");
  h.SetMinRight(2);
  Expect(h, "computer", "com-put-er");
  Expect(h, "Hyphenation", "Hy-phen-ation"); // case folding
  h.SetMinRight(3);
  Expect(h, "computer", "com-puter");
  // Exception list (hyph-en-us.hyp.txt): "as-so-ciate"
  Expect(h, "associate", "as-so-ciate");
  Hyphenator gb;
  Load(&gb, "en-GB");
  Expect(gb, "hyphenation", "hy-phen-a-tion");
}

static void TestSpanish() {
  Hyphenator h;
  Load(&h, "es");
  h.SetMinRight(2);
  Expect(h, "computadora", "compu-tado-ra");
  Expect(h, "extraordinario", "ex-tra-or-di-na-rio");
  Expect(h, "Computadora", "Compu-tado-ra");
  Expect(h, "murci\xC3\xA9lago", "mur-cié-la-go");
  // Default right_min = 3 drops the final break.
  h.SetMinRight(3);
  Expect(h, "computadora", "compu-tadora");
}

static void TestOtherLanguages() {
  Hyphenator fr, de, it, pt, ca;
  Load(&fr, "fr");
  Load(&de, "de");
  Load(&it, "it");
  Load(&pt, "pt-BR");
  Load(&ca, "ca");
  fr.SetMinRight(2);
  de.SetMinRight(2);
  it.SetMinRight(2);
  pt.SetMinRight(2);
  ca.SetMinRight(2);
  Expect(fr, "ordinateur", "or-di-na-teur");
  Expect(fr, "\xC3\xA9l\xC3\xA9phant", "\xC3\xA9l\xC3\xA9-phant");
  Expect(de, "Donaudampfschifffahrt", "Do-nau-dampf-schiff-fahrt");
  Expect(de, "Silbentrennung", "Sil-ben-tren-nung");
  Expect(de, "sch\xC3\xB6ne", "sch\xC3\xB6-ne");
  Expect(it, "computer", "com-pu-ter");
  Expect(it, "bellissimo", "bel-lis-si-mo");
  Expect(pt, "computador", "com-pu-ta-dor");
  Expect(ca, "ordinador", "or-di-na-dor");
}

static void TestSoftHyphen() {
  Hyphenator h;
  Load(&h, "en-US");
  // SHY (U+00AD) is authoritative: breaks only after the soft hyphens, minimums
  // and patterns ignored. Hy() prints the marker after the SHY.
  Expect(h, "hy\xC2\xAD" "phenation", "hy\xC2\xAD-phenation");
  Expect(h, "a\xC2\xAD" "bc", "a\xC2\xAD-bc"); // would violate left_min
  // Trailing SHY is not an inner break.
  Expect(h, "word\xC2\xAD", "word\xC2\xAD");
  std::vector<uint32_t> cps = Decode("in\xC2\xADter\xC2\xADnational");
  std::vector<uint8_t> br(cps.size(), 0);
  ++g_checks;
  if (!h.Hyphenate(cps.data(), cps.size(), br.data())) test::Fail("shy return");
  int count = 0;
  for (size_t i = 0; i < br.size(); ++i) count += br[i];
  test::ExpectEq("shy break count", count, 2);
}

static void TestMinimumsAndIgnored() {
  Hyphenator h;
  Load(&h, "en-US");
  h.SetMinLeft(2);
  h.SetMinRight(3);
  // Words shorter than left+right never break (these patterns follow hyph-utf8,
  // e.g. es gives compu-tado-ra, not the dictionary syllabification).
  Expect(h, "table", "ta-ble");
  Expect(h, "cat", "cat");
  Expect(h, "go", "go");
  Expect(h, "a", "a");
  // Larger minimums remove breaks.
  h.SetMinLeft(4);
  h.SetMinRight(4);
  Expect(h, "hyphenation", "hyphen-ation");
  h.SetMinLeft(2);
  h.SetMinRight(3);
  // Digits and unknown characters disable hyphenation of the word.
  Expect(h, "hyphenation2", "hyphenation2");
  Expect(h, "4hyphenation", "4hyphenation");
  Expect(h, "hyphen\xE2\x80\x94" "ation", "hyphen\xE2\x80\x94" "ation");
  // Boundaries: no break before first/after last letter.
  std::vector<uint32_t> cps = Decode("hyphenation");
  std::vector<uint8_t> br(cps.size(), 0xFF);
  h.Hyphenate(cps.data(), cps.size(), br.data());
  ++g_checks;
  if (br[0] || br[cps.size() - 1] || br[cps.size() - 2])
    test::Fail("edge breaks must be zero");
  // Empty / null safety.
  uint8_t dummy[1] = {7};
  ++g_checks;
  if (h.Hyphenate(nullptr, 0, dummy)) test::Fail("empty word");
  Hyphenator unloaded;
  ++g_checks;
  if (unloaded.loaded() || unloaded.Hyphenate(cps.data(), cps.size(), br.data()))
    test::Fail("unloaded hyphenator must not break");
  // Garbage image is rejected.
  const uint8_t junk[32] = {'N', 'O', 'P', 'E'};
  ++g_checks;
  if (unloaded.LoadMemory(junk, sizeof(junk))) test::Fail("junk accepted");
  ++g_checks;
  if (unloaded.LoadFile("sdmc/does/not/exist.hyb")) test::Fail("missing file accepted");
}

static void TestFootprint() {
  const char *langs[] = {"en-US", "en-GB", "es", "fr", "de", "it", "pt", "ca"};
  size_t total = 0;
  for (size_t i = 0; i < sizeof(langs) / sizeof(langs[0]); ++i) {
    Hyphenator h;
    Load(&h, langs[i]);
    printf("hyphenation footprint: %-6s %7zu bytes\n",
           hyphenation::PatternNameForLanguage(langs[i]), h.MemoryBytes());
    total += h.MemoryBytes();
    ++g_checks;
    if (h.MemoryBytes() == 0 || h.MemoryBytes() > 512 * 1024)
      test::Fail("unexpected footprint");
  }
  printf("hyphenation footprint: total  %7zu bytes\n", total);
}

static std::vector<uint8_t> ReadAll(const std::string &path) {
  std::vector<uint8_t> out;
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) test::Fail("cannot open " + path);
  uint8_t buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
  fclose(f);
  return out;
}

static void Wr32(std::vector<uint8_t> *v, size_t off, uint32_t x) {
  for (int i = 0; i < 4; ++i) (*v)[off + i] = (uint8_t)(x >> (8 * i));
}

static void TestCorruptImages() {
  std::string path;
  PathForLanguage("en-US", &path);
  const std::vector<uint8_t> good = ReadAll(path);
  Hyphenator h;
  ++g_checks;
  if (!h.LoadMemory(good.data(), good.size())) test::Fail("pristine image rejected");

  const size_t alpha = good[4] | (good[5] << 8);
  const uint32_t nodes = good[8] | (good[9] << 8) | (good[10] << 16) | ((uint32_t)good[11] << 24);
  const uint32_t pool = good[12] | (good[13] << 8) | (good[14] << 16) | ((uint32_t)good[15] << 24);
  const uint32_t exc = good[16] | (good[17] << 8) | (good[18] << 16) | ((uint32_t)good[19] << 24);
  const size_t nodes_off = 24 + alpha * 4;
  const size_t exc_off = nodes_off + (size_t)nodes * 8 + pool;
  const size_t exc_data = exc_off + (size_t)exc * 4;

  // Find a node with children and one with a value offset.
  size_t kid_node = 0, val_node = 0;
  for (uint32_t i = 0; i < nodes; ++i) {
    const uint8_t *nd = &good[nodes_off + (size_t)i * 8];
    if (!kid_node && nd[1]) kid_node = i;
    if (!val_node && (nd[2] | nd[3])) val_node = i;
  }
  if (!kid_node || !val_node || !exc) test::Fail("fixture lacks nodes/exceptions");

  struct Mut { const char *name; std::vector<uint8_t> img; } muts[4];
  muts[0].name = "child range beyond node_count";
  muts[0].img = good;
  Wr32(&muts[0].img, nodes_off + kid_node * 8 + 4, nodes - 1);
  muts[1].name = "value offset beyond pool";
  muts[1].img = good;
  muts[1].img[nodes_off + val_node * 8 + 2] = 0xFF;
  muts[1].img[nodes_off + val_node * 8 + 3] = 0xFF;
  muts[2].name = "exception offset beyond exc_data";
  muts[2].img = good;
  Wr32(&muts[2].img, exc_off, (uint32_t)(good.size() - exc_data));
  muts[3].name = "exception entry overruns exc_data";
  muts[3].img = good;
  Wr32(&muts[3].img, exc_off, (uint32_t)(good.size() - exc_data - 1));
  muts[3].img[good.size() - 1] = 0xFF; // len byte of last byte claims 255 letters
  for (int i = 0; i < 4; ++i) {
    ++g_checks;
    if (h.LoadMemory(muts[i].img.data(), muts[i].img.size()))
      test::Fail(std::string("corrupt image accepted: ") + muts[i].name);
    ++g_checks;
    if (h.loaded()) test::Fail("failed load must leave hyphenator unloaded");
  }
}

int main() {
  TestLanguageMapping();
  TestResolvePath();
  TestEnglish();
  TestSpanish();
  TestOtherLanguages();
  TestSoftHyphen();
  TestMinimumsAndIgnored();
  TestFootprint();
  TestCorruptImages();
  if (g_failures) test::Fail(std::to_string(g_failures) + " hyphenation mismatches");
  printf("test_hyphenation: %d checks passed\n", g_checks);
  return 0;
}
