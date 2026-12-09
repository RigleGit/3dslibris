/*
    3dslibris - font_chunk_stream.h

    Summary:
    - Lazily filled, LRU chunk cache over a FILE*, used as the read backend of
      an FT_Stream for fallback faces. FreeType does many small seeks/reads per
      glyph; on SD each costs milliseconds, in RAM chunks they cost nothing.
    - Pure logic: no FreeType, no 3DS headers. The FT_Stream glue lives in
      FontManager.
*/

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace font_chunk {

static const size_t kChunkBytes = 64u * 1024u;

class ChunkFile {
public:
  typedef uint64_t (*ClockFn)();

  // Opens path read-only. capacity_chunks is clamped to the file's chunk
  // count. Returns nullptr on open/alloc failure or an empty file.
  static ChunkFile *Open(const char *path, size_t capacity_chunks,
                         ClockFn clock = nullptr);
  ~ChunkFile();

  // FT_Stream read semantics: count == 0 is a seek and returns 0; otherwise
  // returns the bytes copied (short at EOF, 0 on I/O failure or past EOF).
  unsigned long Read(unsigned long offset, unsigned char *buffer,
                     unsigned long count);

  unsigned long Size() const { return size_; }
  size_t Capacity() const { return capacity_; }
  uint32_t Loads() const { return loads_; }
  uint32_t BytesRead() const { return bytes_read_; }
  uint32_t ReadMs() const { return read_ms_; }
  // Number of chunks currently resident (tests).
  size_t Resident() const;

private:
  struct Slot {
    unsigned char *data;
    size_t chunk;
    uint32_t last_used;
    bool used;
  };
  ChunkFile() {}
  const unsigned char *Chunk(size_t index, size_t *length);
  bool LoadInto(Slot *slot, size_t index);

  FILE *fp_ = nullptr;
  unsigned long size_ = 0;
  size_t num_chunks_ = 0;
  size_t capacity_ = 0;
  Slot *slots_ = nullptr;
  int *chunk_slot_ = nullptr; // chunk index -> slot, -1 when absent
  uint32_t tick_ = 0;
  uint32_t loads_ = 0, bytes_read_ = 0, read_ms_ = 0;
  ClockFn clock_ = nullptr;
};

} // namespace font_chunk
