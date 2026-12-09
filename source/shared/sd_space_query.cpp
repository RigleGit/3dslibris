#include "shared/sd_space_query.h"
#include "shared/debug_log.h"
#include "shared/sd_space_monitor.h"
#include <3ds.h>

namespace sd_space_query {
bool Query(uint64_t *free_bytes, uint64_t *total_bytes) {
  FS_ArchiveResource resource;
  if (R_FAILED(FSUSER_GetSdmcArchiveResource(&resource)))
    return false;
  const uint64_t cluster = (uint64_t)resource.clusterSize;
  if (free_bytes)
    *free_bytes = (uint64_t)resource.freeClusters * cluster;
  if (total_bytes)
    *total_bytes = (uint64_t)resource.totalClusters * cluster;
  return true;
}

void Refresh(IStatusReporter *reporter) {
  (void)reporter;
  sd_space_monitor::SetQuery(Query);
  sd_space_monitor::Evaluate();
  const sd_space_monitor::State &s = sd_space_monitor::Get();
  (void)s;
  DBG_LOGF(reporter, "SDSPACE free_mb=%u total_mb=%u slow_writes=%u notice=%u",
           (unsigned)(s.free_bytes >> 20), (unsigned)(s.total_bytes >> 20),
           s.slow_writes, (unsigned)s.last);
}
} // namespace sd_space_query
