#pragma once
#include <cstddef>
#include <string>
class IStatusReporter;
namespace cache_io_probe {
struct Stats {
  size_t read_bytes = 0, write_bytes = 0, read_calls = 0, write_calls = 0;
  bool ok = false, cancelled = false;
};
Stats Run(const std::string &temporary, IStatusReporter *reporter,
          bool (*poll)(void *), void *context, size_t bytes = 1024 * 1024);
// Console comparison of how a 1 MiB cache file is written: appended to a new
// file, written after one up-front ftruncate, and overwritten in place. Logs
// "CACHE PROBE mode=append|prealloc|inplace bytes=%u ms=%llu" and removes
// every file it created. Returns false on any I/O failure.
bool RunWriteModes(const std::string &base_path, IStatusReporter *reporter,
                   size_t bytes = 1024 * 1024, size_t chunk = 64 * 1024);
} // namespace cache_io_probe
