/*
    3dslibris - mobi_kf8.h

    KF8 (AZW3) front end for the MOBI pipeline. A KF8 book stores its HTML as
    skeletons (the markup with the body emptied) plus fragments that belong at
    an insert position inside each skeleton, in the order
    skeleton0, its fragments, skeleton1, its fragments, ... (flow 0 of the
    FDST). The Translator rebuilds one skeleton at a time and rewrites the
    kindle: links in place, so the stream the MOBI extractor reads has the
    same length and offsets as the raw flow 0 and positions are interchangeable
    with the NCX (fragment id, offset) pairs.

    Layout, INDX tags and FDST offsets follow calibre's reader
    (calibre/ebooks/mobi/reader/{headers,mobi8,index,ncx}.py).
*/

#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

#include "formats/mobi/mobi_record_reader.h"

namespace mobi_kf8 {

// Largest skeleton plus fragments held at once (decoded window + rebuilt part).
const uint32_t kMaxPartBytes = 4u * 1024u * 1024u;
// Largest flow 0 accepted (the stream tier's own limit).
const uint32_t kMaxFlowBytes = 64u * 1024u * 1024u;

struct Chunk {
  uint32_t insert_pos; // position in the rebuilt flow 0 (raw coordinates)
  uint32_t length;
};

struct Skeleton {
  uint32_t start;       // offset of the skeleton in the raw flow 0
  uint32_t length;      // skeleton bytes
  uint32_t first_chunk; // index into Layout::chunks
  uint32_t chunk_count;
  uint32_t total;       // skeleton + all its fragments
};

struct Layout {
  std::vector<Skeleton> skeletons;
  std::vector<Chunk> chunks; // indexed by the fragment id of kindle:pos links
  uint32_t flow0_size;       // sum of Skeleton::total = size of the stream
  Layout() : flow0_size(0) {}
  // (fragment id, offset) -> position in the stream; false when out of range.
  bool ResolvePos(uint32_t fid, uint32_t off, uint32_t *pos) const;
};

// TooLarge: well formed, but a skeleton with its fragments (or the whole flow)
// exceeds what is rebuilt in memory; reported as an unsupported book.
enum LoadStatus { LoadOk, LoadCorrupt, LoadTooLarge, LoadNoMemory, LoadIoError };

// Reads the SKEL, FRAG and FDST indexes. skel/frag are the record numbers from
// record 0; fdst may be kNullIndex. Corrupt covers any inconsistent table.
LoadStatus LoadLayout(const mobi_record_reader::RecordReader &reader,
                      uint32_t skel_index, uint32_t frag_index,
                      uint32_t fdst_index, uint32_t fdst_count, Layout *out);

// Source of decoded text records, in order.
class RecordSource {
public:
  virtual ~RecordSource() {}
  enum Status { Data, End, Failed, NoMemory, IoError };
  // Data: *out holds the next decoded record. End: no records left.
  virtual Status Next(std::string *out) = 0;
};

class Translator {
public:
  enum Status { Part, Done, Failed, NoMemory, IoError };
  Translator();
  // layout and source stay owned by the caller. Restarts from the first
  // skeleton; the source must restart from the first record as well.
  void Begin(const Layout *layout, RecordSource *source);
  // Part: *out holds the next rebuilt skeleton with its links rewritten.
  Status Next(std::string *out);
  size_t PartsDone() const { return next_; }

private:
  const Layout *layout_;
  RecordSource *source_;
  size_t next_;
  uint64_t base_; // raw offset of window_[0]
  std::string window_, record_;
  bool ended_;
  Translator(const Translator &);
  Translator &operator=(const Translator &);
};

// Overwrites the first <head>...</head> with spaces (length unchanged).
bool BlankHead(std::string *part);

// Rewrites, without changing the length of part: src="kindle:embed:NNNN..."
// becomes recindex="NNNNN" (decimal, what MOBI7 images use) and
// href="kindle:pos:fid:XXXX:off:YYYY" becomes filepos=NNNNNNNNNN, and an
// attribute pointing at kindle:flow: (CSS/SVG flows, not pictures) is blanked.
// Returns the number of attributes changed.
size_t RewriteLinks(const Layout &layout, std::string *part);

// True when the file's record 0 is a KF8 header (version 8). Cheap: reads the
// Palm header and the first bytes of record 0.
bool IsKf8File(const char *path);

} // namespace mobi_kf8
