#include "shared/sd_space_monitor.h"
#include <cassert>
#include <cstring>

using namespace sd_space_policy;
static const uint64_t GB = 1024ull * 1024 * 1024;

static bool g_ok = true;
static uint64_t g_free = 0, g_total = 0;
static bool Query(uint64_t *f, uint64_t *t) {
  *f = g_free;
  *t = g_total;
  return g_ok;
}
static void Reset() {
  sd_space_monitor::State &s = sd_space_monitor::Get();
  s = sd_space_monitor::State();
  sd_space_monitor::SetQuery(Query);
  g_ok = true;
}

int main() {
  // Thresholds: below 2 GiB or below 5 percent of the card.
  assert(Decide(1800ull * 1024 * 1024, 29 * GB, 0, false) == LowSpace);
  assert(Decide(2 * GB, 29 * GB, 0, false) == NoNotice);
  assert(Decide(2 * GB - 1, 29 * GB, 0, false) == LowSpace);
  assert(Decide(10 * GB, 256 * GB, 0, false) == LowSpace);  // < 5 percent
  assert(Decide(13 * GB, 256 * GB, 0, false) == NoNotice);  // > 5 percent
  assert(Decide(100 * GB, 128 * GB, 0, false) == NoNotice);
  // Slow write alone, and low space wins over slow write.
  assert(Decide(100 * GB, 128 * GB, 1, false) == SlowWrite);
  assert(Decide(1 * GB, 128 * GB, 3, false) == LowSpace);
  // Unknown card size never alerts on space.
  assert(Decide(0, 0, 0, false) == NoNotice);
  // Once per session.
  assert(Decide(1 * GB, 128 * GB, 3, true) == NoNotice);

  char text[128];
  Message(LowSpace, 1800ull * 1024 * 1024, text, sizeof(text));
  assert(strstr(text, "almost full (1.7 GB free)") || strstr(text, "(1.8 GB free)"));
  Message(SlowWrite, 0, text, sizeof(text));
  assert(strstr(text, "writing slowly"));

  // Slow write threshold: strictly above 1000 ms.
  Reset();
  sd_space_monitor::NoteWrite(1000);
  sd_space_monitor::NoteWrite(50);
  assert(sd_space_monitor::Get().slow_writes == 0);
  sd_space_monitor::NoteWrite(1001);
  assert(sd_space_monitor::Get().slow_writes == 1);

  // Healthy card: no notice.
  Reset();
  g_free = 100 * GB;
  g_total = 128 * GB;
  assert(sd_space_monitor::Evaluate());
  std::string msg;
  assert(!sd_space_monitor::TakePending(&msg));

  // Low space: one pending notice, never a second one in the session.
  Reset();
  g_free = 1 * GB;
  g_total = 128 * GB;
  sd_space_monitor::Evaluate();
  assert(sd_space_monitor::TakePending(&msg) && msg.find("almost full") != std::string::npos);
  assert(!sd_space_monitor::TakePending(&msg));
  sd_space_monitor::Evaluate();
  sd_space_monitor::NoteWrite(5000);
  sd_space_monitor::Evaluate();
  assert(!sd_space_monitor::TakePending(&msg));

  // Slow write with plenty of space.
  Reset();
  g_free = 100 * GB;
  g_total = 128 * GB;
  sd_space_monitor::NoteWrite(3000);
  sd_space_monitor::Evaluate();
  assert(sd_space_monitor::TakePending(&msg) && msg.find("writing slowly") != std::string::npos);

  // The library keeps drawing the notice until a book is opened.
  Reset();
  g_free = 1 * GB;
  g_total = 128 * GB;
  sd_space_monitor::Evaluate();
  assert(sd_space_monitor::PeekPending(&msg));
  assert(sd_space_monitor::PeekPending(&msg));
  sd_space_monitor::Dismiss();
  assert(!sd_space_monitor::PeekPending(&msg));
  sd_space_monitor::Evaluate();
  assert(!sd_space_monitor::PeekPending(&msg));

  // Failed query without slow writes: silent.
  Reset();
  g_ok = false;
  assert(!sd_space_monitor::Evaluate());
  assert(!sd_space_monitor::TakePending(&msg));
  puts("sd space policy: thresholds, once-per-session and slow writes passed");
}
