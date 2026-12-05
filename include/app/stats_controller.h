#pragma once

#include <stdint.h>
#include <string>

#include "app/frame_input.h"
#include "stats/reading_stats.h"
#include "ui/button.h"

class App;
class Book;

// Owns the reading statistics store and session tracker, drives them from the
// main loop, and draws the statistics screen (AppMode::Stats).
class StatsController {
public:
  explicit StatsController(App &app);

  // Boot: loads the file; a missing or corrupt one gives an empty store.
  void Load();
  // Once per frame from the main loop, after the mode handler ran.
  void Tick(const FrameInput &input);
  // HOME/sleep or exit request. Memory only: safe inside the APT hook.
  void EndSession();
  // Main loop idle frames and shutdown. Writes only when the tracker asks.
  void Flush(bool force);
  void ToggleFinished(Book *book);
  bool IsFinished(Book *book) const;
  const reading_stats::Store &store() const { return store_; }

  void Open();
  void RunFrame(const FrameInput &input);

private:
  void Draw();
  Book *ShownBook() const;
  bool BuildKey(Book *book, std::string *key) const;

  App &app_;
  reading_stats::Store store_;
  reading_stats::SessionTracker tracker_;
  Button back_button_;
  Button finished_button_;
  Book *cached_book_;
  std::string cached_key_;
  bool wait_release_;
};
