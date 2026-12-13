#include "ui/cover_cache.hpp"
#include "core/util/hash.hpp"

#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QImageReader>

#include "core/tags/tag_io.hpp"
#include "ui/qt_util.hpp"

#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace bh::ui {
namespace {

// Decodes to `size` pixels. JPEG decoders can scale while decoding, so a 4000px embedded cover
// never has to exist in memory at full size. Their scaling is soft, though, so they only take it
// down to 4x the target and a smooth scale does the rest, which looks the same as from full size.
QImage read_scaled(QImageReader& reader, int size) {
  reader.setAutoTransform(true);
  const QSize full = reader.size();
  const int coarse = size * 4;
  if (full.isValid() && (full.width() > coarse || full.height() > coarse))
    reader.setScaledSize(full.scaled(coarse, coarse, Qt::KeepAspectRatio));
  QImage img = reader.read();
  if (img.isNull()) return img;
  if (img.width() > size || img.height() > size)
    img = img.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  return img;
}

qint64 pixmap_bytes(const QPixmap& pm) {
  return pm.isNull() ? 64 : static_cast<qint64>(pm.width()) * pm.height() * ((pm.depth() + 7) / 8) + 64;
}

}  // namespace

CoverCache::CoverCache(db::Database& db, qint64 budget_bytes) : art_(db), budget_(budget_bytes) {
  // Decoding is mostly I/O and one core's worth of work; two workers keep a screenful arriving
  // quickly without competing with the audio and UI threads.
  pool_.setMaxThreadCount(2);
  pool_.setThreadPriority(QThread::LowPriority);
  notify_.setSingleShot(true);
  notify_.setInterval(16);
  connect(&notify_, &QTimer::timeout, this, &CoverCache::loaded);
}

CoverCache::~CoverCache() {
  pool_.clear();
  pool_.waitForDone();
}

std::optional<CoverCache::Source> CoverCache::source_of(ArtId id) {
  auto hash = art_.hash(id);
  auto places = art_.sources(id);
  if (!hash || !*hash || !places) return std::nullopt;
  return Source{**hash, std::move(*places)};
}

// Tries every place the image is known to be and decodes the first whose bytes still are that
// image: a song's embedded cover or an image file may have been replaced since it was recorded,
// and showing whatever is there now would show the wrong picture. Touches no UI state, so it
// runs on any thread.
QImage CoverCache::decode(const Source& src, int size) {
  QImage img;
  for (const std::string& s : src.places) {
    std::vector<unsigned char> bytes;
    if (s.starts_with("embedded:")) {
      auto cover = tags::read_cover(path_from_utf8(s.substr(9)));
      if (!cover || !*cover) continue;
      bytes = std::move((*cover)->data);
    } else if (s.starts_with("file:")) {
      QFile f(qs(s.substr(5)));
      if (!f.open(QIODevice::ReadOnly)) continue;
      const QByteArray all = f.readAll();
      bytes.assign(all.begin(), all.end());
    } else {
      continue;
    }
    if (bytes.empty() || content_hash(bytes) != src.hash) continue;
    QByteArray data = QByteArray::fromRawData(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    img = read_scaled(reader, size);
    break;
  }
  if (!img.isNull() && !img.hasAlphaChannel() && img.format() != QImage::Format_RGB32)
    img = img.convertToFormat(QImage::Format_RGB32);
  return img;
}

void CoverCache::insert(const Key& key, QPixmap pm) {
  // Negative results are cached too, so missing art isn't looked up on every paint.
  const qint64 cost = pixmap_bytes(pm);
  lru_.push_front(key);
  cache_.emplace(key, Entry{std::move(pm), cost, lru_.begin()});
  bytes_ += cost;
  bool evicted = false;
  while (bytes_ > budget_ && lru_.size() > 1) {
    auto victim = cache_.find(lru_.back());
    bytes_ -= victim->second.bytes;
    cache_.erase(victim);
    lru_.pop_back();
    evicted = true;
  }
#if defined(__GLIBC__)
  // Decoded covers are large allocations; give freed pages back to the system now and then.
  static int since_trim = 0;
  if (evicted && ++since_trim >= 64) {
    since_trim = 0;
    malloc_trim(0);
  }
#else
  (void)evicted;
#endif
}

QPixmap CoverCache::get(ArtId id, int size) {
  if (!id) return {};
  const Key key{id.value, size};
  if (auto it = cache_.find(key); it != cache_.end()) {
    lru_.splice(lru_.begin(), lru_, it->second.lru);
    return it->second.pixmap;
  }
  QImage img;
  if (auto src = source_of(id)) img = decode(*src, size);
  QPixmap pm = img.isNull() ? QPixmap() : QPixmap::fromImage(std::move(img));
  pending_.erase(key);  // a background load of the same cover is now redundant (its result is ignored)
  insert(key, pm);
  return pm;
}

QPixmap CoverCache::request(ArtId id, int size, bool* loading) {
  *loading = false;
  if (!id) return {};
  const Key key{id.value, size};
  if (auto it = cache_.find(key); it != cache_.end()) {
    lru_.splice(lru_.begin(), lru_, it->second.lru);
    return it->second.pixmap;
  }
  if (!pending_.contains(key)) schedule(id, size);
  if (auto it = cache_.find(key); it != cache_.end()) return it->second.pixmap;  // scheduling found nothing to load
  *loading = true;
  return cached_any(id, size);
}

void CoverCache::schedule(ArtId id, int size) {
  const Key key{id.value, size};
  auto src = source_of(id);
  if (!src) return insert(key, QPixmap());
  pending_.insert(key);
  const std::uint64_t seq = ++issued_;
  const std::uint64_t epoch = epoch_;
  // Newest first: what is on screen now matters more than what was scrolled past.
  pool_.start(QRunnable::create([this, key, size, seq, epoch, src = std::move(*src)] {
    // Scrolled far past it since: skip the work; it is asked for again if it comes back into view.
    const bool stale = issued_.load(std::memory_order_relaxed) - seq > 512;
    QImage img = stale ? QImage() : decode(src, size);
    QMetaObject::invokeMethod(this, [this, key, img = std::move(img), epoch, stale]() mutable {
      if (stale && epoch == epoch_) pending_.erase(key);
      else arrived(key, std::move(img), epoch);
    }, Qt::QueuedConnection);
  }), ++priority_);
}

void CoverCache::arrived(Key key, QImage image, std::uint64_t epoch) {
  if (epoch != epoch_) return;  // the cache was cleared meanwhile; this is a stale picture
  if (pending_.erase(key) == 0 || cache_.contains(key)) return;
  insert(key, image.isNull() ? QPixmap() : QPixmap::fromImage(std::move(image)));
  if (!notify_.isActive()) notify_.start();
}

QPixmap CoverCache::cached_any(ArtId id, int size) {
  if (!id) return {};
  auto it = cache_.lower_bound(Key{id.value, size});
  if (it == cache_.end() || it->first.first != id.value || it->second.pixmap.isNull()) {
    if (it == cache_.begin()) return {};
    --it;
    if (it->first.first != id.value || it->second.pixmap.isNull()) return {};
  }
  lru_.splice(lru_.begin(), lru_, it->second.lru);
  return it->second.pixmap;
}

void CoverCache::clear() {
  ++epoch_;
  pool_.clear();
  pending_.clear();
  cache_.clear();
  lru_.clear();
  bytes_ = 0;
#if defined(__GLIBC__)
  malloc_trim(0);
#endif
}

}  // namespace bh::ui
