#pragma once
#include <QPixmap>
#include <list>
#include <map>

#include "core/db/art_repo.hpp"

namespace bh::ui {

// Loads cover images from where the scanner found them (an embedded picture or an image
// file) and keeps recently used scaled versions, up to a fixed memory budget. UI thread only.
class CoverCache {
 public:
  static constexpr qint64 kDefaultBudget = 64ll << 20;

  explicit CoverCache(db::Database& db, qint64 budget_bytes = kDefaultBudget) : art_(db), budget_(budget_bytes) {}
  // Null pixmap if there is no art or it can't be read.
  QPixmap get(ArtId id, int size);
  // Whatever size of this cover is already in memory (the closest at or above `size`, else the
  // largest below it) without decoding anything. Null if none is cached.
  QPixmap cached_any(ArtId id, int size);
  void clear();
  qint64 bytes() const { return bytes_; }

 private:
  using Key = std::pair<std::int64_t, int>;
  struct Entry {
    QPixmap pixmap;
    qint64 bytes;
    std::list<Key>::iterator lru;
  };
  QImage load(ArtId id, int size);

  db::ArtRepo art_;
  qint64 budget_;
  qint64 bytes_ = 0;
  std::list<Key> lru_;  // most recently used first
  std::map<Key, Entry> cache_;
};

}  // namespace bh::ui
