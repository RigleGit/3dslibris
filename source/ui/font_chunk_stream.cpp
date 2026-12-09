#include "ui/font_chunk_stream.h"

#include <new>
#include <stdlib.h>
#include <string.h>

namespace font_chunk {

ChunkFile *ChunkFile::Open(const char *path, size_t capacity_chunks,
                           ClockFn clock) {
  if (!path || capacity_chunks == 0)
    return nullptr;
  FILE *fp = fopen(path, "rb");
  if (!fp)
    return nullptr;
  long len = -1;
  if (fseek(fp, 0, SEEK_END) == 0)
    len = ftell(fp);
  if (len <= 0) {
    fclose(fp);
    return nullptr;
  }
  ChunkFile *cf = new (std::nothrow) ChunkFile();
  if (!cf) {
    fclose(fp);
    return nullptr;
  }
  cf->fp_ = fp;
  cf->size_ = (unsigned long)len;
  cf->num_chunks_ = ((size_t)len + kChunkBytes - 1) / kChunkBytes;
  cf->capacity_ =
      capacity_chunks < cf->num_chunks_ ? capacity_chunks : cf->num_chunks_;
  cf->clock_ = clock;
  cf->slots_ = (Slot *)calloc(cf->capacity_, sizeof(Slot));
  cf->chunk_slot_ = (int *)malloc(cf->num_chunks_ * sizeof(int));
  if (!cf->slots_ || !cf->chunk_slot_) {
    delete cf;
    return nullptr;
  }
  for (size_t i = 0; i < cf->num_chunks_; ++i)
    cf->chunk_slot_[i] = -1;
  return cf;
}

ChunkFile::~ChunkFile() {
  if (slots_) {
    for (size_t i = 0; i < capacity_; ++i)
      free(slots_[i].data);
  }
  free(slots_);
  free(chunk_slot_);
  if (fp_)
    fclose(fp_);
}

size_t ChunkFile::Resident() const {
  size_t n = 0;
  for (size_t i = 0; i < capacity_; ++i)
    if (slots_[i].used)
      ++n;
  return n;
}

bool ChunkFile::LoadInto(Slot *slot, size_t index) {
  const unsigned long offset = (unsigned long)(index * kChunkBytes);
  size_t need = kChunkBytes;
  if (size_ - offset < need)
    need = size_ - offset;
  if (!slot->data) {
    slot->data = (unsigned char *)malloc(kChunkBytes);
    if (!slot->data)
      return false;
  }
  const uint64_t begin = clock_ ? clock_() : 0;
  bool ok = fseek(fp_, (long)offset, SEEK_SET) == 0 &&
            fread(slot->data, 1, need, fp_) == need;
  if (clock_)
    read_ms_ += (uint32_t)(clock_() - begin);
  if (!ok)
    return false;
  ++loads_;
  bytes_read_ += (uint32_t)need;
  return true;
}

const unsigned char *ChunkFile::Chunk(size_t index, size_t *length) {
  if (index >= num_chunks_)
    return nullptr;
  const unsigned long offset = (unsigned long)(index * kChunkBytes);
  *length = size_ - offset < kChunkBytes ? size_ - offset : kChunkBytes;

  const int hit = chunk_slot_[index];
  if (hit >= 0) {
    slots_[hit].last_used = ++tick_;
    return slots_[hit].data;
  }
  // Prefer an unused slot, otherwise evict the least recently used one.
  int victim = -1;
  for (size_t i = 0; i < capacity_; ++i) {
    if (!slots_[i].used) {
      victim = (int)i;
      break;
    }
    if (victim < 0 || slots_[i].last_used < slots_[victim].last_used)
      victim = (int)i;
  }
  if (!slots_[victim].data) {
    slots_[victim].data = (unsigned char *)malloc(kChunkBytes);
    if (!slots_[victim].data) {
      // Out of memory: degrade to the resident slots instead of failing.
      victim = -1;
      for (size_t i = 0; i < capacity_; ++i)
        if (slots_[i].used &&
            (victim < 0 || slots_[i].last_used < slots_[victim].last_used))
          victim = (int)i;
      if (victim < 0)
        return nullptr;
    }
  }
  Slot *slot = &slots_[victim];
  if (slot->used) {
    chunk_slot_[slot->chunk] = -1;
    slot->used = false;
  }
  if (!LoadInto(slot, index))
    return nullptr;
  slot->used = true;
  slot->chunk = index;
  slot->last_used = ++tick_;
  chunk_slot_[index] = victim;
  return slot->data;
}

unsigned long ChunkFile::Read(unsigned long offset, unsigned char *buffer,
                              unsigned long count) {
  if (count == 0 || !buffer || offset >= size_)
    return 0;
  if (count > size_ - offset)
    count = size_ - offset;
  unsigned long done = 0;
  while (done < count) {
    const unsigned long pos = offset + done;
    size_t length = 0;
    const unsigned char *chunk = Chunk(pos / kChunkBytes, &length);
    if (!chunk)
      return 0; // FreeType treats a short read as an error.
    const size_t inner = pos % kChunkBytes;
    size_t n = length - inner;
    if (n > count - done)
      n = count - done;
    memcpy(buffer + done, chunk + inner, n);
    done += n;
  }
  return done;
}

} // namespace font_chunk
