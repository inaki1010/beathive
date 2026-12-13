#pragma once
#include <QObject>
#include <QPixmap>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <list>
#include <map>
#include <set>

#include "core/db/art_repo.hpp"

namespace bh::ui {

// Loads cover images from where the scanner found them (an embedded picture or an image
// file) and keeps recently used scaled versions, up to a fixed memory budget. UI thread only.
//
// Decoding a cover means opening the audio file or image, hashing it and decoding it, which is
// far too slow to do while painting. Views that draw many covers use request(), which never
// decodes on the calling thread: it hands back what is already in memory and loads the rest on
// worker threads, then emits loaded() so the view can repaint. get() is for the occasional single
// cover (the one playing) that is wanted right now.
class CoverCache : public QObject {
  Q_OBJECT
 public:
  static constexpr qint64 kDefaultBudget = 64ll << 20;

  explicit CoverCache(db::Database& db, qint64 budget_bytes = kDefaultBudget);
  ~CoverCache() override;
  // Null pixmap if there is no art or it can't be read. Decodes on the calling thread if needed.
  QPixmap get(ArtId id, int size);
  // This cover at exactly `size` if it is in memory. Otherwise a load is started in the
  // background, `*loading` is set, and the result is the closest size already in memory (or null),
  // good enough to draw until loaded() fires.
  QPixmap request(ArtId id, int size, bool* loading);
  // Whatever size of this cover is already in memory (the closest at or above `size`, else the
  // largest below it) without decoding anything. Null if none is cached.
  QPixmap cached_any(ArtId id, int size);
  void clear();
  qint64 bytes() const { return bytes_; }

 signals:
  // Covers requested earlier have arrived. Batched, so a screenful costs one repaint.
  void loaded();

 private:
  using Key = std::pair<std::int64_t, int>;
  struct Entry {
    QPixmap pixmap;
    qint64 bytes;
    std::list<Key>::iterator lru;
  };
  struct Source {
    std::string hash;
    std::vector<std::string> places;
  };
  static QImage decode(const Source& src, int size);
  std::optional<Source> source_of(ArtId id);
  void insert(const Key& key, QPixmap pm);
  void schedule(ArtId id, int size);
  void arrived(Key key, QImage image, std::uint64_t epoch);

  db::ArtRepo art_;
  qint64 budget_;
  qint64 bytes_ = 0;
  std::list<Key> lru_;  // most recently used first
  std::map<Key, Entry> cache_;
  QThreadPool pool_;
  std::set<Key> pending_;
  std::atomic<std::uint64_t> issued_{0};  // jobs handed out so far; a job that fell far behind is skipped
  std::uint64_t epoch_ = 0;               // bumped by clear(), so results of an older library are dropped
  int priority_ = 0;
  QTimer notify_;
};

}  // namespace bh::ui
