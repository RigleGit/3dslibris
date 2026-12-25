/*
    3dslibris - docx_numbering.h

    List numbering of a WordprocessingML package: parses word/numbering.xml and
    counts paragraphs to give each one its marker ("3.", "b)", "1.2", a bullet).
    Knows nothing of the reader, so host tests can cover it on its own.
    Input is untrusted: definitions, levels and counters are all bounded.
*/

#pragma once

#include <expat.h>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace docx_numbering {

static const int kLevels = 9;

// A w:numId or w:ilvl value, or -1 when it is not a small decimal number.
int ParseId(const char *val);

class Numbering {
public:
  Numbering();

  // expat handlers for numbering.xml; userdata is the Numbering.
  static void XMLCALL StartElement(void *self, const char *el,
                                   const char **attr);
  static void XMLCALL EndElement(void *self, const char *el);

  void Clear();
  bool Empty() const { return nums_.empty(); }

  // A list level can name the paragraph style that uses it (w:lvl/w:pStyle).
  // True when some list does so for `style_id`.
  bool FindStyleLink(const std::string &style_id, int *num_id, int *level);
  // The level of `num_id`'s list linked to `style_id`, or -1.
  int LinkedLevel(int num_id, const std::string &style_id);

  // Counts one paragraph of list `num_id` at `level` and returns its marker in
  // UTF-8, without the following space; empty when it shows none.
  std::string Advance(int num_id, int level, bool *bullet);
  // Forgets all counts: each document part is numbered on its own.
  void ResetCounters();

private:
  struct Level {
    std::string text;  // w:lvlText, "%1." etc.
    std::string style; // w:pStyle
    int start;
    signed char restart; // w:lvlRestart, -1 unset
    unsigned char format;
    bool legal;   // w:isLgl
    bool picture; // picture bullet
    Level();
  };
  struct Abstract {
    int levels[kLevels]; // index into levels_, -1 absent
    std::string style_link, num_style_link;
    Abstract();
  };
  struct Num {
    int abstract_id;
    int levels[kLevels];
    int start_override[kLevels]; // -1 absent
    Num();
  };
  struct Count {
    int value[kLevels];
    unsigned started; // bit per level
    Count() : value(), started(0) {}
  };

  void Start(const char *local, const char **attr);
  void End(const char *local);
  // Looked up once, so a long document does not rescan every list.
  void Index();
  const Abstract *Resolve(int abstract_id, int *resolved_id);
  const Level *LevelOf(const Num &num, const Abstract &list, int level) const;
  int StartOf(const Num &num, const Abstract &list, int level) const;

  std::vector<Level> levels_;
  std::map<int, Abstract> abstracts_;
  std::map<int, Num> nums_;
  std::map<int, Count> counts_;      // by abstract list
  std::map<int, unsigned> num_used_; // levels each num has numbered
  std::map<std::string, int> list_styles_;               // styleLink -> list
  std::map<std::string, std::pair<int, int> > linked_;   // pStyle -> num, level
  bool indexed_;

  // Parse state.
  Abstract *abstract_;
  Num *num_;
  Level *level_;
  int override_level_;
  int properties_depth_; // inside w:pPr / w:rPr of a level
};

} // namespace docx_numbering
