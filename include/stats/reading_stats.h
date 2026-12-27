/*
    3dslibris - reading_stats.h
    Reading statistics: per-book and global totals, per-day reading time,
    streaks, and a session tracker. Pure logic with no 3DS dependencies so it
    is covered by host tests. The wall clock and a millisecond clock are always
    passed in by the caller.

    Time model: the 3DS RTC holds local time and time(NULL) reports it as if it
    were UTC, so day = wall / 86400 matches the on-screen clock. Time accrued
    in a tick is credited to the day of that tick, so a session that crosses
    midnight splits at the first tick after midnight.
*/

#ifndef READING_STATS_H
#define READING_STATS_H

#include <stddef.h>
#include <stdint.h>
#include <map>
#include <string>
#include <vector>

namespace reading_stats {

// Without input for this long the reading clock stops and the session ends.
static const uint32_t kIdleThresholdMs = 2 * 60 * 1000;
// A forward page turn counts as "read" only after this long on the page.
static const uint32_t kMinPageDwellMs = 2000;
// Arriving at the end by a jump or by flipping finishes the book only after
// this long there: two seconds are enough to glance at a page, not to read it.
static const uint32_t kFinishDwellMs = 30 * 1000;
// Sessions shorter than this with no pages read are not counted.
static const uint32_t kMinSessionSeconds = 30;
// A day counts for streaks from this much reading.
static const uint32_t kStreakDayMinSeconds = 60;
// Per-day history kept on disk.
static const uint32_t kMaxDayHistory = 400;
// Periodic safety flush while a session is running (only on idle frames).
static const uint32_t kPeriodicFlushMs = 5 * 60 * 1000;
// Auto-finish threshold, in percent of the book.
static const int kFinishedPercent = 99;

struct BookStats {
  uint32_t total_seconds;
  uint32_t sessions;
  uint32_t pages_read;
  uint32_t first_read;         // wall time, 0 = never
  uint32_t last_read;
  uint32_t finished_at;        // wall time of finishing, valid when finished
  uint16_t progress_permille;  // last known position, 0..1000
  uint16_t furthest_permille;  // furthest position reached
  uint8_t finished;
  BookStats()
      : total_seconds(0), sessions(0), pages_read(0), first_read(0),
        last_read(0), finished_at(0), progress_permille(0),
        furthest_permille(0), finished(0) {}
};

struct DayEntry {
  uint32_t day;  // wall / 86400
  uint32_t seconds;
};

uint32_t DayOf(uint32_t wall);
// Calendar year of a day number (proleptic Gregorian).
int YearOfDay(uint32_t day);
// First day number of the given year.
uint32_t FirstDayOfYear(int year);
void CivilFromDay(uint32_t day, int *year, int *month, int *mday);
// "1h 05m", "12m", "<1m".
void FormatDuration(uint32_t seconds, char *buf, size_t n);
// "2026-12-05", or "-" for 0.
void FormatDate(uint32_t wall, char *buf, size_t n);
// Minutes left for `remaining_seconds_per_page * pages`, rounded up, min 1.
int RemainingMinutes(uint32_t pages, uint32_t seconds_per_page);
// Shared "reached the end of the book" rule (>= 99%, needs two pages).
bool IsFinishedPosition(int position, int page_count);
uint16_t ProgressPermille(int position, int page_count);

class Store;

enum ProgressKind { kProgressUnknown, kProgressPercent, kProgressDone };
// Library label for one book from the stored stats: "Done", "NN%", or nothing
// (kProgressUnknown) when the book has no recorded progress yet.
ProgressKind ProgressLabel(const Store *store, const char *folder,
                           const char *filename, char *buf, size_t n);

class Store {
 public:
  Store();

  // Key matches the saved book state key (folder + "\n" + filename).
  static std::string KeyFor(const char *folder, const char *filename);

  BookStats *Find(const std::string &key);
  const BookStats *Find(const std::string &key) const;
  BookStats *GetOrCreate(const std::string &key);
  size_t BookCount() const { return books_.size(); }

  // Adds reading time to the totals and to the given day.
  void AddSeconds(uint32_t day, uint32_t seconds);
  uint32_t SecondsOnDay(uint32_t day) const;
  uint32_t SecondsInRange(uint32_t first_day, uint32_t last_day) const;
  // Streak ending today, or yesterday while today has no reading yet.
  void Streaks(uint32_t today, uint32_t *current, uint32_t *best) const;
  uint32_t BooksFinishedInYear(int year) const;
  uint32_t BooksFinishedTotal() const;
  // Pages per hour over all tracked reading, -1 when there is too little data.
  int AveragePagesPerHour() const;
  // Seconds per page of one book, 0 when unknown.
  static uint32_t SecondsPerPage(const BookStats &b);

  void SetFinished(const std::string &key, bool finished, uint32_t wall);

  uint32_t total_seconds() const { return total_seconds_; }
  uint32_t total_pages() const { return total_pages_; }
  uint32_t total_sessions() const { return total_sessions_; }
  void AddPages(uint32_t n) { total_pages_ += n; dirty_ = true; }
  void AddSession() { total_sessions_++; dirty_ = true; }
  const std::vector<DayEntry> &days() const { return days_; }

  bool dirty() const { return dirty_; }
  void MarkDirty() { dirty_ = true; }
  void Clear();

  // Binary format v1, little endian, FNV-1a checked.
  void Serialize(std::string *out) const;
  // Returns false (store left empty) on any structural or checksum error.
  bool Parse(const unsigned char *data, size_t size);
  // Primary file first, then the backup; a corrupt file is skipped.
  // Returns true when a file was parsed. Missing files give an empty store.
  bool Load(const std::string &path, const std::string &backup);
  // Atomic: temp file, then rename (keeps a backup of the previous file).
  bool Save(const std::string &path, const std::string &temp,
            const std::string &backup);

 private:
  std::map<std::string, BookStats> books_;
  std::vector<DayEntry> days_;  // ascending by day
  uint32_t total_seconds_;
  uint32_t total_pages_;
  uint32_t total_sessions_;
  uint32_t best_streak_;
  bool dirty_;
};

// What the tracker needs to know about the displayed book each frame.
struct BookView {
  const char *key;
  int position;
  int page_count;
};

class SessionTracker {
 public:
  explicit SessionTracker(Store *store);

  // Call once per frame. `view` is NULL when no book page is being read.
  // `input` is true when the user pressed or held anything this frame.
  void Tick(uint64_t now_ms, uint32_t wall, const BookView *view, bool input);
  // HOME/sleep, book close or exit: closes the session (no I/O).
  void EndSession(uint64_t now_ms, uint32_t wall);
  // True when the store should be written now (session ended, or the periodic
  // safety interval elapsed on an active session).
  bool ShouldFlush(uint64_t now_ms) const;
  void FlushDone(uint64_t now_ms);
  // The save failed: keep the data dirty and retry after the periodic
  // interval, even without an active session.
  void FlushFailed(uint64_t now_ms);
  void RequestFlush() { flush_requested_ = true; }

  bool active() const { return active_; }
  uint32_t session_seconds() const { return session_seconds_; }
  uint32_t session_pages() const { return session_pages_; }

 private:
  void Start(const BookView &v, uint64_t now_ms);
  void Credit(uint64_t ms, uint32_t wall);
  void UpdateProgress(int position, int page_count);
  void Finish(uint32_t wall);

  Store *store_;
  BookStats *book_;
  std::string key_;
  bool active_;
  bool paused_for_idle_;
  bool flush_requested_;
  bool retry_pending_;
  uint64_t retry_at_ms_;
  uint64_t last_input_ms_;
  uint64_t last_tick_ms_;
  uint64_t last_page_ms_;
  uint64_t last_flush_ms_;
  uint32_t pending_ms_;
  uint32_t session_seconds_;
  uint32_t session_pages_;
  int last_pos_;
  int last_count_;
  bool finish_pending_;  // at the end, not yet counted as read
};

}  // namespace reading_stats

#endif
