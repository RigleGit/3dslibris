#include "stats/reading_stats.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "test_assert.h"

using namespace reading_stats;

static const uint32_t kDay = 86400;
// 2026-12-05 00:00:00 (day 20792)
static const uint32_t kBase = 20792u * kDay;

static std::string TempDir() {
  const char *tmp = getenv("TMPDIR");
  std::string pattern = std::string(tmp ? tmp : "/tmp") + "/3dslibris-stats-XXXXXX";
  std::vector<char> buf(pattern.begin(), pattern.end());
  buf.push_back(0);
  if (!mkdtemp(buf.data()))
    test::Fail("mkdtemp");
  return std::string(buf.data());
}

// Drives the tracker with one tick per second.
struct Clock {
  uint64_t ms;
  uint32_t wall;
  Clock(uint32_t w) : ms(1000000), wall(w) {}
  void Advance(uint32_t seconds) {
    ms += (uint64_t)seconds * 1000;
    wall += seconds;
  }
};

static void Run(SessionTracker &t, Clock &c, const BookView &v, uint32_t seconds,
                bool input_every_second) {
  for (uint32_t i = 0; i < seconds; i++) {
    c.Advance(1);
    t.Tick(c.ms, c.wall, &v, input_every_second);
  }
}

static void TestIdleGap() {
  Store s;
  SessionTracker t(&s);
  Clock c(kBase + 10 * 3600);
  BookView v = {"f\nbook.epub", 0, 100};
  t.Tick(c.ms, c.wall, &v, true);
  Run(t, c, v, 60, true);
  const BookStats *b = s.Find("f\nbook.epub");
  test::ExpectNotNull("book", b);
  test::ExpectEqU("60s of input", b->total_seconds, 60);
  // 10 idle minutes: the clock stops idle_threshold after the last input.
  Run(t, c, v, 600, false);
  test::ExpectEqU("idle credit capped", b->total_seconds,
                  60 + kIdleThresholdMs / 1000);
  test::ExpectFalse("session closed by idle", t.active());
  test::ExpectEqU("one session", b->sessions, 1);
  test::ExpectTrue("flush requested at session end", t.ShouldFlush(c.ms));
  t.FlushDone(c.ms);
  test::ExpectFalse("flush done", t.ShouldFlush(c.ms));
  // Still idle: no new session and no time.
  Run(t, c, v, 100, false);
  test::ExpectEqU("no credit while paused", b->total_seconds,
                  60 + kIdleThresholdMs / 1000);
  // Input resumes with a new session.
  Run(t, c, v, 10, true);
  test::ExpectTrue("resumed", t.active());
  test::ExpectEqU("resumed credit", b->total_seconds,
                  60 + kIdleThresholdMs / 1000 + 9);
  t.EndSession(c.ms, c.wall);
  test::ExpectEqU("second session counted only if long enough", b->sessions, 1);
  test::ExpectEqU("store total matches", s.total_seconds(), b->total_seconds);
}

static void TestSuspendClosesSession() {
  Store s;
  SessionTracker t(&s);
  Clock c(kBase + 3600);
  BookView v = {"k", 0, 50};
  t.Tick(c.ms, c.wall, &v, true);
  Run(t, c, v, 90, true);
  t.EndSession(c.ms, c.wall);  // HOME pressed
  test::ExpectFalse("ended", t.active());
  const BookStats *b = s.Find("k");
  test::ExpectEqU("90s", b->total_seconds, 90);
  test::ExpectEqU("sessions", b->sessions, 1);
  // Two hours later the console wakes up: nothing is credited for the sleep.
  c.Advance(7200);
  t.Tick(c.ms, c.wall, &v, false);
  test::ExpectTrue("new session on resume (page shown)", t.active());
  test::ExpectEqU("sleep not credited", b->total_seconds, 90);
}

static void TestPagesAndFinished() {
  Store s;
  SessionTracker t(&s);
  Clock c(kBase + 5000);
  BookView v = {"k", 0, 100};
  t.Tick(c.ms, c.wall, &v, true);
  // Page turns every 3 s count; instant flips do not.
  for (int i = 1; i <= 10; i++) {
    Run(t, c, v, 3, false);
    v.position = i;
    t.Tick(c.ms, c.wall, &v, true);
  }
  const BookStats *b = s.Find("k");
  test::ExpectEqU("pages counted", b->pages_read, 10);
  c.Advance(0);
  v.position = 11;
  t.Tick(c.ms, c.wall, &v, true);  // same instant as the previous turn
  test::ExpectEqU("flip not counted", b->pages_read, 10);
  // Jump forward by many pages is progress but not pages read.
  Run(t, c, v, 3, false);
  v.position = 50;
  t.Tick(c.ms, c.wall, &v, true);
  test::ExpectEqU("jump not counted", b->pages_read, 10);
  test::ExpectEqU("progress", b->progress_permille, 505);
  test::ExpectFalse("not finished", b->finished != 0);
  // Relayout changes the page count; no spurious page or finish.
  v.page_count = 200;
  t.Tick(c.ms, c.wall, &v, true);
  test::ExpectEqU("relayout no pages", b->pages_read, 10);
  // Turning the page into the last 1% finishes the book once.
  v.position = 196;
  t.Tick(c.ms, c.wall, &v, true);
  test::ExpectFalse("not finished before 99%", b->finished != 0);
  Run(t, c, v, 3, false);
  v.position = 197;  // 198/200 = 99%
  t.Tick(c.ms, c.wall, &v, true);
  test::ExpectTrue("finished at 99%", b->finished != 0);
  test::ExpectEqU("finish date", b->finished_at, c.wall);
  const uint32_t first_finish = b->finished_at;
  Run(t, c, v, 3, false);
  v.position = 199;
  t.Tick(c.ms, c.wall, &v, true);
  test::ExpectEqU("finish date kept", b->finished_at, first_finish);
}

static void TestFinishedRule() {
  test::ExpectFalse("one page book", IsFinishedPosition(0, 1));
  test::ExpectTrue("last of 2", IsFinishedPosition(1, 2));
  test::ExpectFalse("first of 2", IsFinishedPosition(0, 2));
  test::ExpectFalse("98 of 100", IsFinishedPosition(97, 100));
  test::ExpectTrue("99 of 100", IsFinishedPosition(98, 100));
  test::ExpectTrue("last of 100", IsFinishedPosition(99, 100));
  test::ExpectFalse("98.5 of 200", IsFinishedPosition(196, 200));
  test::ExpectTrue("198 of 200", IsFinishedPosition(197, 200));
  test::ExpectEqU("permille start", ProgressPermille(0, 100), 0);
  test::ExpectEqU("permille end", ProgressPermille(99, 100), 1000);
  test::ExpectEqU("permille mid", ProgressPermille(50, 101), 500);
}

static void TestManualFinishedToggleSticks() {
  Store s;
  SessionTracker t(&s);
  Clock c(kBase);
  BookView v = {"k", 98, 100};
  t.Tick(c.ms, c.wall, &v, true);
  Run(t, c, v, 5, true);
  s.SetFinished("k", true, c.wall);
  test::ExpectTrue("manual finish", s.Find("k")->finished != 0);
  s.SetFinished("k", false, c.wall);
  Run(t, c, v, 5, true);  // still on the last page: must not re-finish
  test::ExpectFalse("unmarked stays unmarked", s.Find("k")->finished != 0);
  test::ExpectEqU("none finished", s.BooksFinishedTotal(), 0);
  // Unknown book can be marked from the library.
  s.SetFinished("x\ny.epub", true, kBase + 5);
  test::ExpectEqU("library mark", s.BooksFinishedTotal(), 1);
}

static void TestMidnightRollover() {
  Store s;
  SessionTracker t(&s);
  // Start 30 s before midnight and read for 90 s.
  Clock c(kBase + kDay - 30);
  BookView v = {"k", 0, 50};
  t.Tick(c.ms, c.wall, &v, true);
  Run(t, c, v, 90, true);
  t.EndSession(c.ms, c.wall);
  const uint32_t day0 = DayOf(kBase);
  test::ExpectEqU("before midnight", s.SecondsOnDay(day0), 29);
  test::ExpectEqU("after midnight", s.SecondsOnDay(day0 + 1), 61);
  test::ExpectEqU("range", s.SecondsInRange(day0, day0 + 1), 90);
  test::ExpectEqU("total", s.total_seconds(), 90);
}

static void AddDay(Store &s, uint32_t day, uint32_t seconds) {
  s.AddSeconds(day, seconds);
}

static void TestStreaks() {
  Store s;
  const uint32_t today = 20792;
  uint32_t cur = 99, best = 99;
  s.Streaks(today, &cur, &best);
  test::ExpectEqU("empty current", cur, 0);
  test::ExpectEqU("empty best", best, 0);
  // Days today-6..today-4 (3 in a row), gap, then today-2..today (3).
  for (uint32_t d = today - 6; d <= today - 4; d++)
    AddDay(s, d, 600);
  for (uint32_t d = today - 2; d <= today; d++)
    AddDay(s, d, 600);
  s.Streaks(today, &cur, &best);
  test::ExpectEqU("current 3", cur, 3);
  test::ExpectEqU("best 3", best, 3);
  // Today without reading does not break the streak yet.
  s.Streaks(today + 1, &cur, &best);
  test::ExpectEqU("grace day", cur, 3);
  // A day later with nothing it is broken.
  s.Streaks(today + 2, &cur, &best);
  test::ExpectEqU("broken", cur, 0);
  test::ExpectEqU("best kept", best, 3);
  // Days under the threshold do not count.
  Store s2;
  AddDay(s2, today - 1, 30);
  AddDay(s2, today, 600);
  s2.Streaks(today, &cur, &best);
  test::ExpectEqU("short day", cur, 1);
  // Filling the gap joins both runs: 7 days.
  AddDay(s, today - 3, 120);
  s.Streaks(today, &cur, &best);
  test::ExpectEqU("joined current", cur, 7);
  test::ExpectEqU("joined best", best, 7);
}

static void TestHistoryPruneKeepsBestStreak() {
  Store s;
  // 10-day streak long ago, then keep adding single days past the window.
  for (uint32_t d = 1000; d < 1010; d++)
    AddDay(s, d, 600);
  for (uint32_t d = 2000; d < 2000 + kMaxDayHistory + 20; d += 2)
    AddDay(s, d, 600);
  test::ExpectTrue("pruned", s.days().size() <= kMaxDayHistory);
  uint32_t cur, best;
  s.Streaks(2000 + kMaxDayHistory + 20, &cur, &best);
  test::ExpectEqU("best survives pruning", best, 10);
}

static void TestAggregates() {
  Store s;
  test::ExpectEq("avg unknown", s.AveragePagesPerHour(), -1);
  BookStats *a = s.GetOrCreate("a");
  a->total_seconds = 3600;
  a->pages_read = 40;
  s.AddSeconds(20792, 3600);
  s.AddPages(40);
  test::ExpectEq("pph", s.AveragePagesPerHour(), 40);
  test::ExpectEqU("spp", Store::SecondsPerPage(*a), 90);
  const int year = YearOfDay(20792);
  test::ExpectEq("year of day", year, 2026);
  test::ExpectEqU("jan 1 2026", FirstDayOfYear(2026), 20454);
  test::ExpectEqU("jan 1 1970", FirstDayOfYear(1970), 0);
  test::ExpectEq("last day of 2025", YearOfDay(20453), 2025);
  test::ExpectEq("first day of 2026", YearOfDay(20454), 2026);
  s.SetFinished("a", true, 20792u * kDay + 100);
  s.SetFinished("b", true, 20453u * kDay + 5);  // 2025
  test::ExpectEqU("finished 2026", s.BooksFinishedInYear(2026), 1);
  test::ExpectEqU("finished 2025", s.BooksFinishedInYear(2025), 1);
  test::ExpectEqU("finished total", s.BooksFinishedTotal(), 2);
}

static void TestFormatting() {
  char b[32];
  FormatDate(20792u * kDay + 5, b, sizeof(b));
  test::ExpectStrEq("date", b, "2026-12-05");
  FormatDate(20454u * kDay, b, sizeof(b));
  test::ExpectStrEq("jan 1", b, "2026-01-01");
  FormatDate(20453u * kDay + 86399, b, sizeof(b));
  test::ExpectStrEq("dec 31", b, "2025-12-31");
  FormatDate(951782400u, b, sizeof(b));  // 2000-02-29
  test::ExpectStrEq("leap day", b, "2000-02-29");
  FormatDate(0, b, sizeof(b));
  test::ExpectStrEq("none", b, "-");
  FormatDuration(30, b, sizeof(b));
  test::ExpectStrEq("under a minute", b, "<1m");
  FormatDuration(12 * 60 + 59, b, sizeof(b));
  test::ExpectStrEq("minutes", b, "12m");
  FormatDuration(3600 + 5 * 60, b, sizeof(b));
  test::ExpectStrEq("hours", b, "1h 05m");
  test::ExpectEq("remaining", RemainingMinutes(10, 90), 15);
  test::ExpectEq("remaining min 1", RemainingMinutes(1, 5), 1);
  test::ExpectEq("remaining none", RemainingMinutes(0, 90), 0);
  test::ExpectEq("remaining unknown", RemainingMinutes(5, 0), -1);
}

static void TestRoundtripAndCorruption() {
  const std::string dir = TempDir();
  const std::string path = dir + "/stats.bin";
  const std::string temp = path + ".tmp";
  const std::string bak = path + ".bak";
  Store s;
  test::ExpectFalse("missing files load as empty", s.Load(path, bak));
  test::ExpectEqU("empty", s.BookCount(), 0);

  BookStats *a = s.GetOrCreate(Store::KeyFor("folder", "a book.epub"));
  a->total_seconds = 1234;
  a->sessions = 7;
  a->pages_read = 99;
  a->first_read = 111;
  a->last_read = 222;
  a->finished = 1;
  a->finished_at = 333;
  a->progress_permille = 640;
  a->furthest_permille = 700;
  s.GetOrCreate("other\nb.txt");
  s.AddSeconds(20791, 100);
  s.AddSeconds(20792, 700);
  s.AddPages(99);
  s.AddSession();
  test::ExpectTrue("save", s.Save(path, temp, bak));
  test::ExpectFalse("clean after save", s.dirty());

  Store r;
  test::ExpectTrue("load", r.Load(path, bak));
  test::ExpectEqU("books", r.BookCount(), 2);
  const BookStats *ra = r.Find(Store::KeyFor("folder", "a book.epub"));
  test::ExpectNotNull("book a", ra);
  test::ExpectEqU("secs", ra->total_seconds, 1234);
  test::ExpectEqU("sessions", ra->sessions, 7);
  test::ExpectEqU("pages", ra->pages_read, 99);
  test::ExpectEqU("first", ra->first_read, 111);
  test::ExpectEqU("last", ra->last_read, 222);
  test::ExpectEqU("fin at", ra->finished_at, 333);
  test::ExpectEqU("progress", ra->progress_permille, 640);
  test::ExpectEqU("furthest", ra->furthest_permille, 700);
  test::ExpectTrue("finished", ra->finished != 0);
  test::ExpectEqU("day", r.SecondsOnDay(20792), 700);
  test::ExpectEqU("total", r.total_seconds(), 800);
  test::ExpectEqU("pages total", r.total_pages(), 99);
  test::ExpectEqU("sessions total", r.total_sessions(), 1);

  // Second save keeps the first as a backup; corrupt the primary.
  r.AddSeconds(20792, 5);
  test::ExpectTrue("second save", r.Save(path, temp, bak));
  std::string bytes;
  r.Serialize(&bytes);
  bytes[bytes.size() / 2] ^= 0x55;
  FILE *fp = fopen(path.c_str(), "wb");
  fwrite(bytes.data(), 1, bytes.size(), fp);
  fclose(fp);
  Store rec;
  test::ExpectTrue("falls back to backup", rec.Load(path, bak));
  test::ExpectEqU("backup content", rec.SecondsOnDay(20792), 700);

  // Everything corrupt: empty store, no crash.
  fp = fopen(bak.c_str(), "wb");
  fputs("garbage", fp);
  fclose(fp);
  Store none;
  none.AddSeconds(1, 5);
  test::ExpectFalse("all corrupt", none.Load(path, bak));
  test::ExpectEqU("emptied", none.total_seconds(), 0);
  test::ExpectEqU("no books", none.BookCount(), 0);

  // Truncations and hostile headers never crash and always fail.
  std::string good;
  r.Serialize(&good);
  for (size_t n = 0; n < good.size(); n += 7) {
    Store t;
    test::ExpectFalse("truncated", t.Parse((const unsigned char *)good.data(), n));
  }
  std::string huge = good;
  huge[16 + 16] = (char)0xFF;  // day_count low byte
  huge[16 + 17] = (char)0xFF;
  Store h;
  test::ExpectFalse("bad counts", h.Parse((const unsigned char *)huge.data(), huge.size()));
  test::ExpectFalse("null", h.Parse(NULL, 0));

  // A stale temp file from an interrupted write is ignored.
  fp = fopen(temp.c_str(), "wb");
  fputs("partial", fp);
  fclose(fp);
  fp = fopen(path.c_str(), "wb");
  fwrite(good.data(), 1, good.size(), fp);
  fclose(fp);
  Store ok;
  test::ExpectTrue("primary ok", ok.Load(path, bak));
}

static void TestBookSwitchAndPeriodicFlush() {
  Store s;
  SessionTracker t(&s);
  Clock c(kBase + 100);
  BookView a = {"a", 0, 50};
  BookView b = {"b", 0, 80};
  t.Tick(c.ms, c.wall, &a, true);
  Run(t, c, a, 40, true);
  t.Tick(c.ms, c.wall, &b, true);  // switched books
  test::ExpectEqU("a credited", s.Find("a")->total_seconds, 40);
  test::ExpectEqU("a session", s.Find("a")->sessions, 1);
  test::ExpectTrue("flush after switch", t.ShouldFlush(c.ms));
  t.FlushDone(c.ms);
  Run(t, c, b, 20, true);
  test::ExpectFalse("no flush mid-session", t.ShouldFlush(c.ms));
  Run(t, c, b, kPeriodicFlushMs / 1000 + 1, true);
  test::ExpectTrue("periodic flush", t.ShouldFlush(c.ms));
  // No book displayed ends the session.
  t.Tick(c.ms, c.wall, NULL, false);
  test::ExpectFalse("ended", t.active());
  test::ExpectTrue("flush after close", t.ShouldFlush(c.ms));
}

static void TestFailedSaveRetriesWithoutSession() {
  Store s;
  SessionTracker t(&s);
  Clock c(kBase + 100);
  BookView a = {"a", 0, 50};
  t.Tick(c.ms, c.wall, &a, true);
  Run(t, c, a, 40, true);
  t.Tick(c.ms, c.wall, NULL, false);  // library: session ended, flush requested
  test::ExpectFalse("ended", t.active());
  test::ExpectTrue("flush due", t.ShouldFlush(c.ms));
  t.FlushFailed(c.ms);  // the save failed
  test::ExpectTrue("still dirty", s.dirty());
  test::ExpectFalse("no immediate retry", t.ShouldFlush(c.ms));
  c.ms += kPeriodicFlushMs - 1;
  test::ExpectFalse("no retry before deadline", t.ShouldFlush(c.ms));
  c.ms += 1;
  test::ExpectTrue("one retry at deadline", t.ShouldFlush(c.ms));
  t.FlushFailed(c.ms);  // fails again: next deadline, not every frame
  test::ExpectFalse("backs off again", t.ShouldFlush(c.ms + 1));
  c.ms += kPeriodicFlushMs;
  test::ExpectTrue("second retry", t.ShouldFlush(c.ms));
  const std::string dir = TempDir();
  test::ExpectTrue("save", s.Save(dir + "/s", dir + "/s.tmp", dir + "/s.bak"));
  t.FlushDone(c.ms);
  test::ExpectFalse("none after success", t.ShouldFlush(c.ms + kPeriodicFlushMs));
  // Still dirty with a stale flag must not retry after success either.
  s.MarkDirty();
  test::ExpectFalse("no retry flag after success", t.ShouldFlush(c.ms + 10 * kPeriodicFlushMs));
}

static void TestRepaginationRefreshesProgress() {
  for (int forward = 0; forward < 2; ++forward) {
    Store s;
    SessionTracker t(&s);
    Clock c(kBase + 100);
    BookView v = {"k", 49, forward ? 100 : 200};
    t.Tick(c.ms, c.wall, &v, true);
    Run(t, c, v, 5, true);
    const BookStats *b = s.Find("k");
    const uint32_t pages = b->pages_read;
    v.page_count = forward ? 200 : 100;  // repagination, no navigation
    Run(t, c, v, 1, true);
    test::ExpectEqU("progress follows page count", b->progress_permille,
                    ProgressPermille(49, v.page_count));
    test::ExpectEqU("pages unchanged", b->pages_read, pages);
    test::ExpectFalse("not finished", b->finished != 0);
    // Repagination with a changed index (relayout remaps the page).
    v.position = 24;
    v.page_count = 100;
    Run(t, c, v, 1, true);
    test::ExpectEqU("progress after remap", b->progress_permille, ProgressPermille(24, 100));
    test::ExpectEqU("pages unchanged after remap", b->pages_read, pages);
    test::ExpectFalse("not finished after remap", b->finished != 0);
  }
  // Furthest keeps its historical maximum when repagination lowers progress.
  Store s;
  SessionTracker t(&s);
  Clock c(kBase + 100);
  BookView v = {"k", 99, 100};
  t.Tick(c.ms, c.wall, &v, true);
  const BookStats *b = s.Find("k");
  v.page_count = 400;
  Run(t, c, v, 1, true);
  test::ExpectEqU("progress lowered", b->progress_permille, ProgressPermille(99, 400));
  test::ExpectEqU("furthest kept", b->furthest_permille, 1000);
  test::ExpectFalse("repagination never finishes", b->finished != 0);
}

// Jumping to the end is not reading it: the reader has to turn into it, or stay.
static void TestFinishNeedsTheEndRead() {
  // A short look after a jump, then back.
  {
    Store s;
    SessionTracker t(&s);
    Clock c(kBase);
    BookView v = {"k", 10, 100};
    t.Tick(c.ms, c.wall, &v, true);
    Run(t, c, v, 5, true);
    v.position = 99;
    t.Tick(c.ms, c.wall, &v, true);
    Run(t, c, v, 20, false);
    test::ExpectFalse("a jump does not finish", s.Find("k")->finished != 0);
    v.position = 10;
    t.Tick(c.ms, c.wall, &v, true);
    Run(t, c, v, 60, true);
    test::ExpectFalse("a short look does not finish", s.Find("k")->finished != 0);
    // Staying at the end after a jump does.
    v.position = 99;
    t.Tick(c.ms, c.wall, &v, true);
    Run(t, c, v, 31, false);
    test::ExpectTrue("reading the end finishes", s.Find("k")->finished != 0);
    test::ExpectEqU("finish date", s.Find("k")->finished_at, c.wall - 1);
  }
  // A held page button runs through the end without reading it.
  {
    Store s;
    SessionTracker t(&s);
    Clock c(kBase);
    BookView v = {"k", 90, 100};
    t.Tick(c.ms, c.wall, &v, true);
    while (v.position < 99) {
      c.ms += 100;
      ++v.position;
      t.Tick(c.ms, c.wall, &v, true);
    }
    test::ExpectFalse("flipping does not finish", s.Find("k")->finished != 0);
  }
  // A two-page book can be finished, turned at any speed.
  for (int quick = 0; quick < 2; ++quick) {
    Store s;
    SessionTracker t(&s);
    Clock c(kBase);
    BookView v = {"k", 0, 2};
    t.Tick(c.ms, c.wall, &v, true);
    Run(t, c, v, quick ? 1 : 3, false);
    v.position = 1;
    t.Tick(c.ms, c.wall, &v, true);
    test::ExpectTrue("normal turn finishes at once",
                     (s.Find("k")->finished != 0) == !quick);
    Run(t, c, v, 31, false);
    test::ExpectTrue("two pages finished", s.Find("k")->finished != 0);
  }
  // Neither a relayout nor coming back to a book left at its end finishes it.
  {
    Store s;
    SessionTracker t(&s);
    Clock c(kBase);
    BookView v = {"k", 50, 100};
    t.Tick(c.ms, c.wall, &v, true);
    v.position = 199;
    v.page_count = 200;
    t.Tick(c.ms, c.wall, &v, true);
    Run(t, c, v, 60, true);
    test::ExpectFalse("relayout does not finish", s.Find("k")->finished != 0);
    t.EndSession(c.ms, c.wall);
    Run(t, c, v, 60, true);
    test::ExpectFalse("reopening does not finish", s.Find("k")->finished != 0);
  }
}

int main() {
  TestFinishNeedsTheEndRead();
  TestFinishedRule();
  TestIdleGap();
  TestSuspendClosesSession();
  TestPagesAndFinished();
  TestManualFinishedToggleSticks();
  TestMidnightRollover();
  TestStreaks();
  TestHistoryPruneKeepsBestStreak();
  TestAggregates();
  TestFormatting();
  TestRoundtripAndCorruption();
  TestBookSwitchAndPeriodicFlush();
  TestFailedSaveRetriesWithoutSession();
  TestRepaginationRefreshesProgress();
  printf("test_reading_stats: all tests passed\n");
  return 0;
}
