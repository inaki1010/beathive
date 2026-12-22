#include "core/model/queue.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace bh {

namespace {
template <typename V, typename T>
void erase_value(V& v, const T& x) { v.erase(std::remove(v.begin(), v.end(), x), v.end()); }
}  // namespace

std::optional<QueueEntry> PlayQueue::current() const {
  if (!current_) return std::nullopt;
  return entries_[*current_];
}

void PlayQueue::point_at(std::optional<std::uint64_t> entry_id) {
  current_.reset();
  if (!entry_id) return;
  auto it = std::ranges::find(entries_, *entry_id, &QueueEntry::entry_id);
  if (it != entries_.end()) current_ = static_cast<std::size_t>(it - entries_.begin());
}

void PlayQueue::shuffle_after_current() {
  if (entries_.empty()) return;
  if (current_) {
    std::rotate(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(*current_),
                entries_.begin() + static_cast<std::ptrdiff_t>(*current_) + 1);
    current_ = 0;
    std::shuffle(entries_.begin() + 1, entries_.end(), rng_);
  } else {
    std::shuffle(entries_.begin(), entries_.end(), rng_);
  }
}

void PlayQueue::set_shuffle(bool on) {
  if (on == shuffle_) return;
  shuffle_ = on;
  const auto cur = current() ? std::optional(current()->entry_id) : std::nullopt;
  if (on) {
    unshuffled_.clear();
    for (const auto& e : entries_) unshuffled_.push_back(e.entry_id);
    shuffle_after_current();
    return;
  }
  // Back to the original order. Entries added while shuffled keep their place relative to the
  // current entry: those after it stay right after it.
  std::unordered_set<std::uint64_t> known(unshuffled_.begin(), unshuffled_.end());
  std::vector<QueueEntry> added_after, rest;
  bool past_current = false;
  for (const auto& e : entries_) {
    if (cur && e.entry_id == *cur) past_current = true;
    if (!known.contains(e.entry_id)) (past_current ? added_after : rest).push_back(e);
  }
  std::vector<QueueEntry> restored;
  for (auto id : unshuffled_) {
    auto it = std::ranges::find(entries_, id, &QueueEntry::entry_id);
    if (it == entries_.end()) continue;  // removed meanwhile
    restored.push_back(*it);
    if (cur && id == *cur) restored.insert(restored.end(), added_after.begin(), added_after.end());
  }
  if (!cur) restored.insert(restored.end(), added_after.begin(), added_after.end());
  restored.insert(restored.end(), rest.begin(), rest.end());
  entries_ = std::move(restored);
  unshuffled_.clear();
  point_at(cur);
}

void PlayQueue::clear() {
  entries_.clear();
  unshuffled_.clear();
  history_.clear();
  current_.reset();
}

void PlayQueue::append(const std::vector<TrackId>& tracks) {
  for (auto t : tracks) {
    entries_.push_back(make(t));
    if (shuffle_) unshuffled_.push_back(entries_.back().entry_id);
  }
}

void PlayQueue::play_next(const std::vector<TrackId>& tracks) {
  auto pos = current_ ? entries_.begin() + static_cast<std::ptrdiff_t>(*current_) + 1 : entries_.begin();
  std::vector<QueueEntry> added;
  for (auto t : tracks) added.push_back(make(t));
  entries_.insert(pos, added.begin(), added.end());
  if (shuffle_) {  // also right after the current entry in the order shuffle-off returns to
    auto at = unshuffled_.begin();
    if (current_)
      if (auto c = std::ranges::find(unshuffled_, entries_[*current_].entry_id); c != unshuffled_.end()) at = c + 1;
    std::vector<std::uint64_t> ids;
    for (auto& e : added) ids.push_back(e.entry_id);
    unshuffled_.insert(at, ids.begin(), ids.end());
  }
}

void PlayQueue::remove(std::uint64_t entry_id) {
  auto it = std::ranges::find(entries_, entry_id, &QueueEntry::entry_id);
  if (it == entries_.end()) return;
  auto idx = static_cast<std::size_t>(it - entries_.begin());
  entries_.erase(it);
  erase_value(unshuffled_, entry_id);
  erase_value(history_, entry_id);

  if (entries_.empty()) {
    current_.reset();
  } else if (current_) {
    // Removing the current entry moves "current" to the one that followed it.
    if (idx < *current_) --*current_;
    if (*current_ >= entries_.size()) current_ = entries_.size() - 1;
  }
}

void PlayQueue::move(std::size_t from, std::size_t to) {
  if (from >= entries_.size() || to >= entries_.size() || from == to) return;
  auto cur_id = current() ? std::optional(current()->entry_id) : std::nullopt;
  auto e = entries_[from];
  entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(from));
  entries_.insert(entries_.begin() + static_cast<std::ptrdiff_t>(to), e);
  point_at(cur_id);
}

void PlayQueue::set_current(std::uint64_t entry_id) {
  auto it = std::ranges::find(entries_, entry_id, &QueueEntry::entry_id);
  if (it == entries_.end()) return;
  if (auto c = current()) history_.push_back(c->entry_id);
  current_ = static_cast<std::size_t>(it - entries_.begin());
}

void PlayQueue::replace(const std::vector<TrackId>& tracks, std::size_t start) {
  clear();
  for (auto t : tracks) entries_.push_back(make(t));
  if (!entries_.empty()) current_ = std::min(start, entries_.size() - 1);
  if (shuffle_) {
    for (const auto& e : entries_) unshuffled_.push_back(e.entry_id);
    shuffle_after_current();
  }
}

void PlayQueue::restore(const std::vector<TrackId>& tracks, std::optional<std::size_t> current, bool shuffle,
                        const std::vector<std::size_t>& original_order) {
  clear();
  shuffle_ = shuffle;
  for (auto t : tracks) entries_.push_back(make(t));
  if (current && *current < entries_.size()) current_ = *current;
  if (!shuffle_) return;
  std::vector<bool> placed(entries_.size(), false);
  for (auto i : original_order)
    if (i < entries_.size() && !placed[i]) {
      placed[i] = true;
      unshuffled_.push_back(entries_[i].entry_id);
    }
  for (std::size_t i = 0; i < entries_.size(); ++i)  // tolerate an incomplete list
    if (!placed[i]) unshuffled_.push_back(entries_[i].entry_id);
}

std::vector<std::size_t> PlayQueue::original_order() const {
  std::vector<std::size_t> out;
  if (!shuffle_) return out;
  std::unordered_map<std::uint64_t, std::size_t> where;
  for (std::size_t i = 0; i < entries_.size(); ++i) where.emplace(entries_[i].entry_id, i);
  for (auto id : unshuffled_)
    if (auto it = where.find(id); it != where.end()) out.push_back(it->second);
  return out;
}

std::optional<QueueEntry> PlayQueue::peek_next() const {
  if (entries_.empty()) return std::nullopt;
  if (!current_) return entries_[0];
  if (repeat_ == RepeatMode::One) return entries_[*current_];
  if (*current_ + 1 < entries_.size()) return entries_[*current_ + 1];
  if (repeat_ == RepeatMode::All) return entries_[0];
  return std::nullopt;
}

std::optional<QueueEntry> PlayQueue::next(bool auto_advance) {
  if (entries_.empty()) return std::nullopt;
  if (!current_) {  // nothing playing: start from the top
    current_ = 0;
    return entries_[0];
  }
  if (auto_advance && repeat_ == RepeatMode::One) return entries_[*current_];

  history_.push_back(entries_[*current_].entry_id);
  if (*current_ + 1 < entries_.size()) {
    ++*current_;
  } else if (repeat_ == RepeatMode::All || !auto_advance) {
    current_ = 0;  // repeat, or the user pressed "next" on the last track: wrap
  } else {
    current_.reset();
    return std::nullopt;
  }
  return entries_[*current_];
}

std::optional<QueueEntry> PlayQueue::previous() {
  if (entries_.empty()) return std::nullopt;
  while (!history_.empty()) {
    auto id = history_.back();
    history_.pop_back();
    auto it = std::ranges::find(entries_, id, &QueueEntry::entry_id);
    if (it == entries_.end()) continue;
    current_ = static_cast<std::size_t>(it - entries_.begin());
    return *it;
  }
  return current();  // no history: restart the current track
}

}  // namespace bh
