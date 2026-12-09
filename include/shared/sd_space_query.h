#pragma once
#include <cstdint>
class IStatusReporter;
namespace sd_space_query {
// Free/total bytes of the SD card. False when the query fails.
bool Query(uint64_t *free_bytes, uint64_t *total_bytes);
// Installs Query in sd_space_monitor, evaluates and logs (debug builds).
void Refresh(IStatusReporter *reporter);
} // namespace sd_space_query
