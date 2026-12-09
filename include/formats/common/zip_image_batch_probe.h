#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <unordered_map>

// Sizes every raster image of a ZIP archive in one sequential pass.
//
// Per-entry probing costs several SD round trips per image (central directory
// seek, local header, open, small reads). Archives with hundreds of tiny images
// are dominated by that latency. This module reads the central directory once,
// sorts the image entries by archive offset and reads the file through a few
// large windows, inflating each entry only as far as stb_image needs.
//
// Results match image_probe_utils::ReadUntilImageInfo + stbi_info_from_memory
// for the same entry (identical 4/16/64 KiB stages). Anything it cannot size
// (encrypted, zip64, unknown method, corrupt data, SVG-looking payloads) is
// simply absent from the result, so callers keep their per-entry fallback.
namespace zip_image_batch {

struct Dim {
  int width;
  int height;
};

// Keyed by NormalizeKey(entry name).
typedef std::unordered_map<std::string, Dim> DimMap;

struct Stats {
  unsigned entries;      // image entries considered
  unsigned sized;        // entries with dimensions
  unsigned bytes_read;   // bytes read through the reader
  unsigned reads;        // reader calls
};

// Reads up to `n` bytes at absolute `offset`. Returns bytes read, <0 on error.
typedef int (*ReadAtFn)(void *ctx, uint32_t offset, unsigned char *dst,
                        unsigned n);

// Lower-cases and maps '\\' to '/', the key convention used for zip lookups.
std::string NormalizeKey(const std::string &name);

// Extension filter: jpg, jpeg, png, gif, bmp, webp (svg is not probed here).
bool IsProbeableImageName(const std::string &name);

// Probes all image entries. `archive_size` is the total file size. `window`
// bounds the working buffer (clamped to 64 KiB..1 MiB). With fewer than
// `min_entries` image entries nothing is probed (stats->entries still set).
// Returns false if the archive layout is unsupported (nothing is stored).
bool ProbeArchive(ReadAtFn read, void *ctx, uint32_t archive_size,
                  size_t window, unsigned min_entries, DimMap *out,
                  Stats *stats);

// FILE*-backed reader for ProbeArchive (ctx is a FILE*).
int ReadAtFile(void *ctx, uint32_t offset, unsigned char *dst, unsigned n);

// Opens `path`, probes it, closes it. Returns false if it cannot be opened.
bool ProbeArchiveFile(const char *path, size_t window, unsigned min_entries,
                      DimMap *out, Stats *stats);

} // namespace zip_image_batch
