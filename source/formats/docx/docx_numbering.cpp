/*
    3dslibris - docx_numbering.cpp

    See docx_numbering.h.
*/

#include "formats/docx/docx_numbering.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace docx_numbering {

namespace {

static const size_t kAbstractMax = 1024;
static const size_t kNumMax = 2048;
static const size_t kLevelMax = 4096;
static const size_t kNameMax = 128;
static const size_t kLevelTextMax = 64;
static const size_t kMarkerMax = 96;
static const int kNumberMax = 999999; // counters stop here
static const int kRomanMax = 3999;
static const int kLetterRepeatMax = 30;
static const int kLinkHopMax = 4; // numStyleLink -> styleLink chains

enum Format {
  kDecimal,
  kDecimalZero,
  kLowerLetter,
  kUpperLetter,
  kLowerRoman,
  kUpperRoman,
  kOrdinal,
  kNone,
  kBullet
};

static const char *LocalName(const char *name) {
  const char *colon = strrchr(name, ':');
  return colon ? colon + 1 : name;
}

static const char *Attr(const char **attr, const char *local) {
  for (int i = 0; attr && attr[i]; i += 2)
    if (!strcmp(LocalName(attr[i]), local))
      return attr[i + 1];
  return NULL;
}

// w:start and w:startOverride: non-negative, capped.
static int ParseStart(const char *val) {
  const long long n = val ? atoll(val) : 0;
  return n <= 0 ? 0 : n >= kNumberMax ? kNumberMax : (int)n;
}

static unsigned char ParseFormat(const char *val) {
  static const struct {
    const char *name;
    unsigned char format;
  } kFormats[] = {{"decimal", kDecimal},         {"decimalZero", kDecimalZero},
                  {"lowerLetter", kLowerLetter}, {"upperLetter", kUpperLetter},
                  {"lowerRoman", kLowerRoman},   {"upperRoman", kUpperRoman},
                  {"ordinal", kOrdinal},         {"none", kNone},
                  {"bullet", kBullet}};
  for (size_t i = 0; val && i < sizeof(kFormats) / sizeof(kFormats[0]); i++)
    if (!strcmp(val, kFormats[i].name))
      return kFormats[i].format;
  return kDecimal;
}

static std::string Decimal(int n) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%d", n);
  return buf;
}

static std::string FormatNumber(int n, unsigned char format) {
  switch (format) {
  case kDecimalZero:
    return n < 10 ? "0" + Decimal(n) : Decimal(n);
  case kLowerLetter:
  case kUpperLetter: {
    // Word counts a..z, aa, bb, ...
    if (n < 1 || (n - 1) / 26 >= kLetterRepeatMax)
      return Decimal(n);
    const char letter =
        (char)((format == kLowerLetter ? 'a' : 'A') + (n - 1) % 26);
    return std::string((size_t)((n - 1) / 26 + 1), letter);
  }
  case kLowerRoman:
  case kUpperRoman: {
    static const struct {
      int value;
      const char *digits;
    } kRoman[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"},
                  {100, "c"},  {90, "xc"},  {50, "l"},  {40, "xl"},
                  {10, "x"},   {9, "ix"},   {5, "v"},   {4, "iv"},
                  {1, "i"}};
    if (n < 1 || n > kRomanMax)
      return Decimal(n);
    std::string out;
    for (size_t i = 0; i < sizeof(kRoman) / sizeof(kRoman[0]); i++)
      for (; n >= kRoman[i].value; n -= kRoman[i].value)
        out += kRoman[i].digits;
    if (format == kUpperRoman)
      for (size_t i = 0; i < out.size(); i++)
        out[i] = (char)(out[i] - 'a' + 'A');
    return out;
  }
  case kOrdinal: {
    const int tens = n % 100, unit = n % 10;
    const char *suffix = (tens >= 11 && tens <= 13) ? "th"
                         : unit == 1                ? "st"
                         : unit == 2                ? "nd"
                         : unit == 3                ? "rd"
                                                    : "th";
    return Decimal(n) + suffix;
  }
  case kNone:
  case kBullet:
    return std::string();
  default:
    return Decimal(n);
  }
}

// Level text can hold tabs and private-use symbol-font characters, which the
// reader's fonts cannot draw.
static std::string CleanMarker(const std::string &in) {
  std::string out;
  for (size_t i = 0; i < in.size() && out.size() < kMarkerMax;) {
    const unsigned char c = (unsigned char)in[i];
    size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    if (len > in.size() - i)
      break;
    const bool private_use =
        len == 3 &&
        (c == 0xEE || (c == 0xEF && (unsigned char)in[i + 1] < 0xA4));
    if (c <= ' ') {
      if (!out.empty() && out[out.size() - 1] != ' ')
        out.push_back(' ');
    } else if (!private_use) {
      out.append(in, i, len);
    }
    i += len;
  }
  if (!out.empty() && out[out.size() - 1] == ' ')
    out.erase(out.size() - 1);
  return out;
}

} // namespace

int ParseId(const char *val) {
  if (!val || !*val || strlen(val) > 10)
    return -1;
  for (const char *p = val; *p; p++)
    if (*p < '0' || *p > '9')
      return -1;
  const long long n = atoll(val);
  return n <= INT_MAX ? (int)n : -1;
}

Numbering::Level::Level()
    : start(0), restart(-1), format(kDecimal), legal(false), picture(false) {}

Numbering::Abstract::Abstract() {
  for (int i = 0; i < kLevels; i++)
    levels[i] = -1;
}

Numbering::Num::Num() : abstract_id(-1) {
  for (int i = 0; i < kLevels; i++)
    levels[i] = start_override[i] = -1;
}

Numbering::Numbering()
    : indexed_(false), abstract_(NULL), num_(NULL), level_(NULL),
      override_level_(-1), properties_depth_(0) {}

void Numbering::Clear() {
  levels_.clear();
  abstracts_.clear();
  nums_.clear();
  list_styles_.clear();
  linked_.clear();
  indexed_ = false;
  ResetCounters();
  abstract_ = NULL;
  num_ = NULL;
  level_ = NULL;
  override_level_ = -1;
  properties_depth_ = 0;
}

void Numbering::ResetCounters() {
  counts_.clear();
  num_used_.clear();
}

void XMLCALL Numbering::StartElement(void *self, const char *el,
                                     const char **attr) {
  ((Numbering *)self)->Start(LocalName(el), attr);
}

void XMLCALL Numbering::EndElement(void *self, const char *el) {
  ((Numbering *)self)->End(LocalName(el));
}

void Numbering::Start(const char *local, const char **attr) {
  indexed_ = false;
  if (!strcmp(local, "pPr") || !strcmp(local, "rPr")) {
    properties_depth_++;
    return;
  }
  if (properties_depth_ > 0)
    return;
  const char *val = Attr(attr, "val");
  if (!strcmp(local, "abstractNum")) {
    const int id = ParseId(Attr(attr, "abstractNumId"));
    abstract_ = NULL;
    if (id >= 0 && (abstracts_.size() < kAbstractMax || abstracts_.count(id)))
      abstract_ = &abstracts_[id];
  } else if (!strcmp(local, "num")) {
    const int id = ParseId(Attr(attr, "numId"));
    num_ = NULL;
    if (id > 0 && (nums_.size() < kNumMax || nums_.count(id)))
      num_ = &nums_[id];
  } else if (!strcmp(local, "lvlOverride")) {
    const int level = ParseId(Attr(attr, "ilvl"));
    override_level_ = level < kLevels ? level : -1;
  } else if (!strcmp(local, "lvl")) {
    const int level = ParseId(Attr(attr, "ilvl"));
    level_ = NULL;
    int *slot = NULL;
    if (level >= 0 && level < kLevels) {
      if (num_ && override_level_ == level)
        slot = &num_->levels[level];
      else if (abstract_)
        slot = &abstract_->levels[level];
    }
    if (slot && levels_.size() < kLevelMax) {
      *slot = (int)levels_.size();
      levels_.push_back(Level());
      level_ = &levels_.back();
    }
  } else if (!strcmp(local, "abstractNumId")) {
    if (num_)
      num_->abstract_id = ParseId(val);
  } else if (!strcmp(local, "startOverride")) {
    if (num_ && override_level_ >= 0 && val)
      num_->start_override[override_level_] = ParseStart(val);
  } else if (level_) {
    if (!strcmp(local, "start")) {
      level_->start = ParseStart(val);
    } else if (!strcmp(local, "numFmt")) {
      level_->format = ParseFormat(val);
    } else if (!strcmp(local, "lvlText") && val) {
      size_t len = strlen(val);
      if (len > kLevelTextMax) {
        len = kLevelTextMax;
        while (len > 0 && ((unsigned char)val[len] & 0xC0) == 0x80)
          len--;
      }
      level_->text.assign(val, len);
    } else if (!strcmp(local, "pStyle") && val && strlen(val) <= kNameMax) {
      level_->style = val;
    } else if (!strcmp(local, "lvlRestart")) {
      const int n = ParseId(val);
      level_->restart = (signed char)(n > kLevels ? kLevels : n);
    } else if (!strcmp(local, "isLgl")) {
      level_->legal = !val || (strcmp(val, "0") && strcmp(val, "false"));
    } else if (!strcmp(local, "lvlPicBulletId")) {
      level_->picture = true;
    }
  } else if (abstract_ && val && strlen(val) <= kNameMax) {
    if (!strcmp(local, "styleLink"))
      abstract_->style_link = val;
    else if (!strcmp(local, "numStyleLink"))
      abstract_->num_style_link = val;
  }
}

void Numbering::End(const char *local) {
  if (!strcmp(local, "pPr") || !strcmp(local, "rPr")) {
    if (properties_depth_ > 0)
      properties_depth_--;
  } else if (!strcmp(local, "lvl")) {
    level_ = NULL;
  } else if (!strcmp(local, "lvlOverride")) {
    override_level_ = -1;
  } else if (!strcmp(local, "abstractNum")) {
    abstract_ = NULL;
  } else if (!strcmp(local, "num")) {
    num_ = NULL;
  }
}

void Numbering::Index() {
  if (indexed_)
    return;
  indexed_ = true;
  list_styles_.clear();
  linked_.clear();
  for (std::map<int, Abstract>::const_iterator it = abstracts_.begin();
       it != abstracts_.end(); ++it)
    if (!it->second.style_link.empty())
      list_styles_.insert(std::make_pair(it->second.style_link, it->first));
  // The lowest numId using a style wins.
  for (std::map<int, Num>::const_iterator num = nums_.begin();
       num != nums_.end(); ++num) {
    const Abstract *list = Resolve(num->second.abstract_id, NULL);
    for (int i = 0; list && i < kLevels; i++) {
      const Level *def = LevelOf(num->second, *list, i);
      if (def && !def->style.empty())
        linked_.insert(
            std::make_pair(def->style, std::make_pair(num->first, i)));
    }
  }
}

// A list that only points at a list style takes its levels from the list that
// defines that style.
const Numbering::Abstract *Numbering::Resolve(int abstract_id,
                                              int *resolved_id) {
  Index();
  std::map<int, Abstract>::const_iterator it = abstracts_.find(abstract_id);
  if (it == abstracts_.end())
    return NULL;
  for (int hop = 0; hop < kLinkHopMax; hop++) {
    if (it->second.num_style_link.empty())
      break;
    std::map<std::string, int>::const_iterator link =
        list_styles_.find(it->second.num_style_link);
    if (link == list_styles_.end() || link->second == it->first)
      break;
    it = abstracts_.find(link->second);
  }
  if (resolved_id)
    *resolved_id = it->first;
  return &it->second;
}

const Numbering::Level *Numbering::LevelOf(const Num &num, const Abstract &list,
                                           int level) const {
  const int at =
      num.levels[level] >= 0 ? num.levels[level] : list.levels[level];
  return at >= 0 ? &levels_[(size_t)at] : NULL;
}

int Numbering::StartOf(const Num &num, const Abstract &list, int level) const {
  if (num.start_override[level] >= 0)
    return num.start_override[level];
  const Level *def = LevelOf(num, list, level);
  return def ? def->start : 1;
}

int Numbering::LinkedLevel(int num_id, const std::string &style_id) {
  std::map<int, Num>::const_iterator num = nums_.find(num_id);
  if (num == nums_.end() || style_id.empty())
    return -1;
  const Abstract *list = Resolve(num->second.abstract_id, NULL);
  for (int i = 0; list && i < kLevels; i++) {
    const Level *def = LevelOf(num->second, *list, i);
    if (def && def->style == style_id)
      return i;
  }
  return -1;
}

bool Numbering::FindStyleLink(const std::string &style_id, int *num_id,
                              int *level) {
  Index();
  std::map<std::string, std::pair<int, int> >::const_iterator it =
      linked_.find(style_id);
  if (it == linked_.end())
    return false;
  *num_id = it->second.first;
  *level = it->second.second;
  return true;
}

std::string Numbering::Advance(int num_id, int level, bool *bullet) {
  *bullet = false;
  std::map<int, Num>::const_iterator found = nums_.find(num_id);
  if (found == nums_.end() || level < 0 || level >= kLevels)
    return std::string();
  const Num &num = found->second;
  int list_id = 0;
  const Abstract *list = Resolve(num.abstract_id, &list_id);
  const Level *def = list ? LevelOf(num, *list, level) : NULL;
  if (!def)
    return std::string();

  Count &count = counts_[list_id];
  unsigned &used = num_used_[num_id];
  // Levels skipped on the way down count as begun.
  for (int i = 0; i < level; i++) {
    if (!(count.started & (1u << i))) {
      count.value[i] = StartOf(num, *list, i);
      count.started |= 1u << i;
      used |= 1u << i;
    }
  }
  const unsigned bit = 1u << level;
  if (num.start_override[level] >= 0 && !(used & bit))
    count.value[level] = num.start_override[level];
  else if (!(count.started & bit))
    count.value[level] = StartOf(num, *list, level);
  else if (count.value[level] < kNumberMax)
    count.value[level]++;
  count.started |= bit;
  used |= bit;
  // Deeper levels start over, unless told not to (0) or to wait for a higher one.
  for (int i = level + 1; i < kLevels; i++) {
    const Level *deeper = LevelOf(num, *list, i);
    const int restart = deeper ? deeper->restart : -1;
    if (restart < 0 || level < restart)
      count.started &= ~(1u << i);
  }

  if (def->format == kBullet || def->picture) {
    *bullet = true;
    return (def->text.empty() && !def->picture) ? std::string()
                                                : std::string("\xE2\x80\xA2");
  }
  std::string out;
  const std::string &text = def->text;
  for (size_t i = 0; i < text.size() && out.size() < kMarkerMax; i++) {
    if (text[i] != '%' || i + 1 >= text.size() || text[i + 1] < '1' ||
        text[i + 1] > '9') {
      out.push_back(text[i]);
      continue;
    }
    const int at = text[++i] - '1';
    const Level *of = LevelOf(num, *list, at);
    if (!of || of->format == kNone || of->format == kBullet)
      continue;
    const int value = (count.started & (1u << at)) ? count.value[at]
                                                   : StartOf(num, *list, at);
    // Legal style shows every number in digits, keeping a leading zero.
    out += FormatNumber(value, def->legal && of->format != kDecimalZero
                                   ? (unsigned char)kDecimal
                                   : of->format);
  }
  return CleanMarker(out);
}

} // namespace docx_numbering
