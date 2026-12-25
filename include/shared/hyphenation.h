#pragma once

// Liang/Knuth pattern hyphenation over a compact binary trie (.hyb files built
// by tools/hyph/build_patterns.py from hyph-utf8 TeX patterns).
//
// Pure module: no App/Book dependencies, no exceptions, no RTTI.

#include <cstddef>
#include <cstdint>
#include <string>

namespace hyphenation {

// One bundled pattern set: file name without extension and its settings label.
struct Pattern {
  const char *name;
  const char *label;
};
extern const Pattern kPatterns[];
extern const size_t kPatternCount;

// Position in kPatterns, or kPatternCount when the name is not bundled.
size_t FindPattern(const std::string &name);

// A book's hyphenation override is "" (automatic: use the book language),
// kOverrideOff, or a name from kPatterns.
extern const char *const kOverrideOff;

// Maps a book language tag to a pattern name from kPatterns, or nullptr when
// unsupported. Besides BCP-47 tags ("es", "en-GB", "pt_BR") it accepts the
// three-letter ISO 639-2 codes some books declare ("eng", "fre", "eng-GB").
const char *PatternNameForLanguage(const char *language);

// "<dir>/<name>.hyb" for a pattern name; returns false when the name is empty.
bool PatternPath(const char *dir, const std::string &name, std::string *out);

// Picks the first existing "<dir>/<name>.hyb" among dirs[0..count) (SD first,
// then romfs). exists(path, ctx) is the caller's file probe. Returns false when
// the name is empty or no candidate exists.
typedef bool (*PathExistsFn)(const char *path, void *ctx);
bool ResolvePatternPath(const char *const *dirs, size_t count,
                        const std::string &name, PathExistsFn exists, void *ctx,
                        std::string *out);

class Hyphenator {
public:
  static const size_t kMaxWordLength = 128;

  Hyphenator();
  ~Hyphenator();

  // Loads a .hyb file into one malloc'd block (size == RAM use).
  bool LoadFile(const char *path);
  // Copies and validates an in-memory .hyb image.
  bool LoadMemory(const uint8_t *data, size_t size);
  void Unload();
  bool loaded() const { return data_ != nullptr; }
  size_t MemoryBytes() const { return size_; }

  void SetMinLeft(unsigned n) { left_min_ = n; }
  void SetMinRight(unsigned n) { right_min_ = n; }
  unsigned min_left() const { return left_min_; }
  unsigned min_right() const { return right_min_; }

  // Marks valid break points in one word.
  //   breaks_out[i] != 0  =>  a line may be broken after cps[i]
  // breaks_out must hold n bytes; it is zero-filled first.
  // - Word with U+00AD: only the soft hyphens are break points (the break is
  //   after the U+00AD itself); patterns, minimums and digits are not applied.
  // - Otherwise: words containing digits or characters outside the language
  //   alphabet get no breaks; exceptions override patterns; left/right minimums
  //   count letters.
  // Returns true when at least one break was marked.
  bool Hyphenate(const uint32_t *cps, size_t n, uint8_t *breaks_out) const;

private:
  Hyphenator(const Hyphenator &);
  Hyphenator &operator=(const Hyphenator &);

  bool Adopt(uint8_t *buf, size_t size);
  int LetterIndex(uint32_t cp) const;
  bool LookupException(const uint8_t *letters, size_t n,
                       const uint8_t **mask) const;

  uint8_t *data_;
  size_t size_;
  unsigned left_min_;
  unsigned right_min_;
  uint32_t alpha_count_;
  uint32_t node_count_;
  uint32_t exc_count_;
  const uint8_t *alphabet_;
  const uint8_t *nodes_;
  const uint8_t *pool_;
  const uint8_t *exc_offsets_;
  const uint8_t *exc_data_;
};

} // namespace hyphenation
