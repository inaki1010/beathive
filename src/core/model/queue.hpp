#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <vector>

#include "core/model/ids.hpp"

namespace bh {

enum class RepeatMode { Off, All, One };

// The "Now Playing" list. Holds track ids only; metadata comes from the library.
// Entries get a unique entry_id so the same track can appear twice and the
// UI can address one occurrence.
//
// Shuffle really reorders the list: the current entry moves to the top and everything else is
// shuffled after it, so the list always shows what plays next. Turning shuffle off puts the
// original order back (keeping the current entry current).
struct QueueEntry {
  std::uint64_t entry_id;
  TrackId track;
};

class PlayQueue {
 public:
  explicit PlayQueue(std::uint32_t seed = std::random_device{}()) : rng_(seed) {}

  const std::vector<QueueEntry>& entries() const { return entries_; }
  std::optional<std::size_t> current_index() const { return current_; }
  std::optional<QueueEntry> current() const;

  RepeatMode repeat() const { return repeat_; }
  bool shuffle() const { return shuffle_; }
  void set_repeat(RepeatMode m) { repeat_ = m; }
  void set_shuffle(bool on);

  void clear();
  void append(const std::vector<TrackId>& tracks);
  void play_next(const std::vector<TrackId>& tracks);  // right after current
  void remove(std::uint64_t entry_id);
  void move(std::size_t from, std::size_t to);
  void set_current(std::uint64_t entry_id);

  // Replaces the queue and starts at `start` (an index into `tracks`).
  void replace(const std::vector<TrackId>& tracks, std::size_t start = 0);

  // Puts back a saved queue exactly as it was, without reshuffling. `original_order` (indices into
  // `tracks`) is what turning shuffle off returns to; only used when `shuffle` is set.
  void restore(const std::vector<TrackId>& tracks, std::optional<std::size_t> current, bool shuffle,
               const std::vector<std::size_t>& original_order);
  // For restore(): the unshuffled order as indices into entries(). Empty when not shuffled.
  std::vector<std::size_t> original_order() const;

  // Advance after a track ends (`auto_advance`, honours RepeatMode::One) or on
  // a user "next" press (never repeats the same track). Returns the new
  // current entry, or nullopt when the queue is finished.
  std::optional<QueueEntry> next(bool auto_advance);
  std::optional<QueueEntry> previous();

  // The entry next(true) would return, without moving.
  std::optional<QueueEntry> peek_next() const;

 private:
  void shuffle_after_current();  // current to the top, the rest in random order
  void point_at(std::optional<std::uint64_t> entry_id);
  QueueEntry make(TrackId t) { return {next_entry_id_++, t}; }

  std::vector<QueueEntry> entries_;
  std::optional<std::size_t> current_;
  RepeatMode repeat_ = RepeatMode::Off;
  bool shuffle_ = false;
  std::uint64_t next_entry_id_ = 1;
  std::vector<std::uint64_t> unshuffled_;  // while shuffled: the order to go back to
  std::vector<std::uint64_t> history_;     // entry ids played, for previous()
  std::mt19937 rng_;
};

}  // namespace bh
