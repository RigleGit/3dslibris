/*
    3dslibris - mobi_kf8.cpp
*/

#include "formats/mobi/mobi_kf8.h"

#include "formats/mobi/mobi_structured_toc_parser.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

namespace mobi_kf8 {
namespace {

const uint32_t kNull = 0xFFFFFFFFu;
const size_t kSparseCap = 8u * 1024u * 1024u;

uint32_t ReadBE32(const unsigned char *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

// Base 32 digits 0-9 A-V (either case), as kindle: links write them.
bool Base32Digit(char c, unsigned *value) {
  if (c >= '0' && c <= '9')
    *value = (unsigned)(c - '0');
  else if (c >= 'A' && c <= 'V')
    *value = 10u + (unsigned)(c - 'A');
  else if (c >= 'a' && c <= 'v')
    *value = 10u + (unsigned)(c - 'a');
  else
    return false;
  return true;
}

// Parses digits at s[*i...]; false when there are none or the value overflows.
bool ParseBase32(const std::string &s, size_t *i, uint32_t *value) {
  uint64_t v = 0;
  size_t p = *i;
  unsigned d = 0;
  while (p < s.size() && Base32Digit(s[p], &d)) {
    v = v * 32u + d;
    if (v > 0xFFFFFFFFull)
      return false;
    ++p;
  }
  if (p == *i)
    return false;
  *i = p;
  *value = (uint32_t)v;
  return true;
}

bool ParseDecimal(const std::string &s, uint32_t *value) {
  if (s.empty() || s.size() > 10)
    return false;
  uint64_t v = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] < '0' || s[i] > '9')
      return false;
    v = v * 10u + (uint64_t)(s[i] - '0');
  }
  if (v > 0xFFFFFFFFull)
    return false;
  *value = (uint32_t)v;
  return true;
}

LoadStatus MapRead(mobi_record_reader::RecordReader::Status st) {
  switch (st) {
  case mobi_record_reader::RecordReader::Ok:
    return LoadOk;
  case mobi_record_reader::RecordReader::NoMemory:
    return LoadNoMemory;
  case mobi_record_reader::RecordReader::IoError:
    return LoadIoError;
  default:
    return LoadCorrupt;
  }
}

// Loads one index (main record, INDX records, CNCX) and reads its entries.
LoadStatus ReadOneIndex(
    const mobi_record_reader::RecordReader &reader, uint32_t index,
    std::vector<mobi_structured_toc_parser::IndexEntry> *entries) {
  const size_t record_count = reader.Offsets().size();
  if (index == kNull || (size_t)index + 1 >= record_count)
    return LoadCorrupt;
  std::string main;
  LoadStatus st = MapRead(reader.Read(index, &main));
  if (st != LoadOk)
    return st;
  uint32_t last = 0;
  if (!mobi_structured_toc_parser::NcxLastRecord(main, index, record_count,
                                                 &last))
    return LoadCorrupt;
  std::vector<std::pair<uint32_t, uint32_t> > ranges;
  ranges.push_back(std::make_pair(index, last));
  std::string sparse;
  std::vector<uint32_t> sparse_offsets;
  st = MapRead(reader.LoadSparse(ranges, kSparseCap, &sparse, &sparse_offsets));
  if (st != LoadOk)
    return st;
  if (!mobi_structured_toc_parser::ReadIndex(sparse, sparse_offsets, index,
                                             entries))
    return LoadCorrupt;
  return LoadOk;
}

bool FirstTag(const mobi_structured_toc_parser::IndexEntry &e, uint8_t tag,
              size_t need, const std::vector<uint32_t> **values) {
  mobi_structured_toc_parser::TagMap::const_iterator it = e.tags.find(tag);
  if (it == e.tags.end() || it->second.size() < need)
    return false;
  *values = &it->second;
  return true;
}

} // namespace

bool Layout::ResolvePos(uint32_t fid, uint32_t off, uint32_t *pos) const {
  if (fid >= chunks.size())
    return false;
  const uint64_t p = (uint64_t)chunks[fid].insert_pos + off;
  if (p > flow0_size)
    return false;
  *pos = (uint32_t)p;
  return true;
}

LoadStatus LoadLayout(const mobi_record_reader::RecordReader &reader,
                      uint32_t skel_index, uint32_t frag_index,
                      uint32_t fdst_index, uint32_t fdst_count, Layout *out) {
  if (!out)
    return LoadCorrupt;
  *out = Layout();
  std::vector<mobi_structured_toc_parser::IndexEntry> skels, frags;
  LoadStatus st = ReadOneIndex(reader, skel_index, &skels);
  if (st != LoadOk)
    return st;
  st = ReadOneIndex(reader, frag_index, &frags);
  if (st != LoadOk)
    return st;

  // End of flow 0 in the raw text, from the FDST (first section).
  uint64_t flow0_end = 0;
  if (fdst_index != kNull && fdst_count > 1 &&
      (size_t)fdst_index + 1 < reader.Offsets().size()) {
    std::string fdst;
    st = MapRead(reader.Read(fdst_index, &fdst));
    if (st != LoadOk)
      return st;
    const unsigned char *d = (const unsigned char *)fdst.data();
    if (fdst.size() < 12 || memcmp(d, "FDST", 4) != 0)
      return LoadCorrupt;
    const uint32_t sec_start = ReadBE32(d + 4);
    const uint32_t num = ReadBE32(d + 8);
    if (num < 1 || (uint64_t)sec_start + 8u > fdst.size())
      return LoadCorrupt;
    if (ReadBE32(d + sec_start) != 0)
      return LoadCorrupt;
    flow0_end = ReadBE32(d + sec_start + 4);
  }

  out->chunks.reserve(frags.size());
  for (size_t i = 0; i < frags.size(); ++i) {
    const std::vector<uint32_t> *t6 = NULL;
    Chunk c;
    if (!ParseDecimal(frags[i].ident, &c.insert_pos) ||
        !FirstTag(frags[i], 6, 2, &t6))
      return LoadCorrupt;
    c.length = (*t6)[1];
    if (c.length > kMaxPartBytes)
      return LoadTooLarge;
    out->chunks.push_back(c);
  }

  uint64_t expected_start = 0;
  uint32_t next_chunk = 0;
  out->skeletons.reserve(skels.size());
  for (size_t i = 0; i < skels.size(); ++i) {
    const std::vector<uint32_t> *t1 = NULL, *t6 = NULL;
    if (!FirstTag(skels[i], 1, 1, &t1) || !FirstTag(skels[i], 6, 2, &t6))
      return LoadCorrupt;
    Skeleton s;
    s.start = (*t6)[0];
    s.length = (*t6)[1];
    s.first_chunk = next_chunk;
    s.chunk_count = (*t1)[0];
    if (s.start != expected_start || s.chunk_count > frags.size() - next_chunk)
      return LoadCorrupt;
    uint64_t total = s.length;
    for (uint32_t c = 0; c < s.chunk_count; ++c)
      total += out->chunks[next_chunk + c].length;
    if (total > kMaxPartBytes)
      return LoadTooLarge;
    s.total = (uint32_t)total;
    next_chunk += s.chunk_count;
    expected_start += total;
    if (expected_start > kMaxFlowBytes)
      return LoadTooLarge;
    out->skeletons.push_back(s);
  }
  if (out->skeletons.empty() || next_chunk != frags.size())
    return LoadCorrupt;
  if (flow0_end && flow0_end != expected_start)
    return LoadCorrupt;
  out->flow0_size = (uint32_t)expected_start;
  return LoadOk;
}

Translator::Translator()
    : layout_(NULL), source_(NULL), next_(0), base_(0), ended_(false) {}

void Translator::Begin(const Layout *layout, RecordSource *source) {
  layout_ = layout;
  source_ = source;
  next_ = 0;
  base_ = 0;
  ended_ = false;
  std::string().swap(window_);
  std::string().swap(record_);
}

Translator::Status Translator::Next(std::string *out) {
  if (!layout_ || !source_ || !out)
    return Failed;
  if (next_ >= layout_->skeletons.size())
    return Done;
  const Skeleton &sk = layout_->skeletons[next_];
  for (;;) {
    // Everything before this skeleton is no longer needed.
    if (base_ < sk.start) {
      const uint64_t drop = sk.start - base_;
      const size_t n = drop < window_.size() ? (size_t)drop : window_.size();
      window_.erase(0, n);
      base_ += n;
    }
    if (base_ == sk.start && window_.size() >= sk.total)
      break;
    if (ended_)
      return Failed;
    const RecordSource::Status st = source_->Next(&record_);
    if (st == RecordSource::End) {
      ended_ = true; // the text stops before the last skeleton ends
      return Failed;
    }
    if (st == RecordSource::NoMemory)
      return NoMemory;
    if (st == RecordSource::IoError)
      return IoError;
    if (st != RecordSource::Data)
      return Failed;
    window_.append(record_);
  }
  std::string &part = *out;
  part.clear();
  part.reserve(sk.total);
  // Fragments normally go in ascending order of position, each after the
  // previous one: then one pass builds the part. Otherwise insert one by one.
  const uint32_t first = sk.first_chunk;
  bool ordered = true;
  uint64_t prev_end = 0; // skeleton offset reached so far
  uint64_t consumed = 0; // fragment bytes inserted so far
  for (uint32_t c = 0; c < sk.chunk_count; ++c) {
    const Chunk &ch = layout_->chunks[first + c];
    if (ch.insert_pos < sk.start) {
      return Failed;
    }
    const uint64_t at = (uint64_t)ch.insert_pos - sk.start;
    if (at < consumed || at - consumed < prev_end ||
        at - consumed > sk.length) {
      ordered = false;
      break;
    }
    prev_end = at - consumed;
    consumed += ch.length;
  }
  const char *skeleton = window_.data(); // the window starts at the skeleton
  const char *frag = skeleton + sk.length;
  if (ordered) {
    uint64_t sk_pos = 0;
    uint64_t consumed2 = 0;
    for (uint32_t c = 0; c < sk.chunk_count; ++c) {
      const Chunk &ch = layout_->chunks[first + c];
      const uint64_t at = (uint64_t)ch.insert_pos - sk.start - consumed2;
      part.append(skeleton + sk_pos, (size_t)(at - sk_pos));
      part.append(frag, ch.length);
      sk_pos = at;
      frag += ch.length;
      consumed2 += ch.length;
    }
    part.append(skeleton + sk_pos, (size_t)(sk.length - sk_pos));
  } else {
    part.assign(skeleton, sk.length);
    for (uint32_t c = 0; c < sk.chunk_count; ++c) {
      const Chunk &ch = layout_->chunks[first + c];
      const uint64_t at = (uint64_t)ch.insert_pos - sk.start;
      if (at > part.size())
        return Failed;
      part.insert((size_t)at, frag, ch.length);
      frag += ch.length;
    }
  }
  if (part.size() != sk.total)
    return Failed;
  // The decoded bytes of this part are not needed again.
  {
    std::string rest(window_, sk.total);
    window_.swap(rest);
    base_ += sk.total;
  }
  BlankHead(&part);
  RewriteLinks(*layout_, &part);
  ++next_;
  return Part;
}

namespace {

// Start of the attribute whose quoted value begins at value_start (the
// character after the opening quote); npos when the shape is not name="...".
size_t AttributeStart(const std::string &s, size_t value_start) {
  if (value_start < 3)
    return std::string::npos;
  const char quote = s[value_start - 1];
  if ((quote != '"' && quote != '\'') || s[value_start - 2] != '=')
    return std::string::npos;
  size_t p = value_start - 2;
  while (p > 0) {
    const unsigned char c = (unsigned char)s[p - 1];
    if (!(isalnum(c) || c == ':' || c == '-' || c == '_'))
      break;
    --p;
  }
  return p == value_start - 2 ? std::string::npos : p;
}

void Overwrite(std::string *s, size_t start, size_t length,
               const char *text) {
  const size_t n = strlen(text);
  memcpy(&(*s)[start], text, n);
  for (size_t i = n; i < length; ++i)
    (*s)[start + i] = ' ';
}

} // namespace

bool BlankHead(std::string *part) {
  // Each KF8 part is a whole document; its head (title, meta, stylesheet
  // links) is not book text and the MOBI extractor would print the title.
  size_t open = part->find("<head");
  if (open == std::string::npos || open + 5 >= part->size() ||
      ((*part)[open + 5] != '>' && !isspace((unsigned char)(*part)[open + 5])))
    return false;
  const size_t close = part->find("</head>", open);
  if (close == std::string::npos)
    return false;
  const size_t end = close + 7;
  memset(&(*part)[open], ' ', end - open);
  return true;
}

size_t RewriteLinks(const Layout &layout, std::string *part) {
  static const char kEmbed[] = "kindle:embed:";
  static const char kPos[] = "kindle:pos:fid:";
  static const char kFlow[] = "kindle:flow:";
  size_t rewritten = 0;
  size_t at = 0;
  while ((at = part->find("kindle:", at)) != std::string::npos) {
    const size_t here = at;
    at += 7;
    const bool embed = part->compare(here, sizeof(kEmbed) - 1, kEmbed) == 0;
    const bool pos = !embed &&
                     part->compare(here, sizeof(kPos) - 1, kPos) == 0;
    const bool flow = !embed && !pos &&
                      part->compare(here, sizeof(kFlow) - 1, kFlow) == 0;
    if (!embed && !pos && !flow)
      continue;
    const size_t attr = AttributeStart(*part, here);
    if (attr == std::string::npos)
      continue;
    const char quote = (*part)[here - 1];
    const size_t close = part->find(quote, here);
    if (close == std::string::npos)
      continue;
    const size_t length = close + 1 - attr;
    if (flow) {
      // A CSS or SVG flow, not a raster resource: the MOBI image code would
      // read its number as a picture record, so the attribute goes.
      Overwrite(part, attr, length, "");
      ++rewritten;
      at = attr + length;
      continue;
    }
    size_t i = here + (embed ? sizeof(kEmbed) - 1 : sizeof(kPos) - 1);
    char text[40];
    uint32_t a = 0;
    if (!ParseBase32(*part, &i, &a))
      continue;
    if (embed) {
      if (a == 0 || a > 65535u)
        continue;
      snprintf(text, sizeof(text), "recindex=\"%05u\"", (unsigned)a);
    } else {
      uint32_t b = 0, p = 0;
      if (part->compare(i, 5, ":off:") != 0)
        continue;
      i += 5;
      if (!ParseBase32(*part, &i, &b) || !layout.ResolvePos(a, b, &p))
        continue;
      snprintf(text, sizeof(text), "filepos=%010u", (unsigned)p);
    }
    if (strlen(text) > length)
      continue;
    Overwrite(part, attr, length, text);
    ++rewritten;
    at = attr + length;
  }
  return rewritten;
}

} // namespace mobi_kf8
