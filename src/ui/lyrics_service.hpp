#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QString>
#include <chrono>
#include <deque>
#include <filesystem>
#include <optional>

#include "core/model/ids.hpp"

class QNetworkReply;

namespace bh {
struct Track;
}

namespace bh::ui {

// Where a track's timed lyrics live, and fetching them from LRCLIB.
//
// Lyrics are an .lrc file next to the audio file ("Song.flac" -> "Song.lrc", or "Song.flac.lrc").
// Lyrics found online are saved there too, so from then on they behave like any local file;
// when that folder isn't writable they go to a cache folder (keyed by the audio path) instead.
class LyricsService : public QObject {
  Q_OBJECT
 public:
  explicit LyricsService(std::filesystem::path cache_dir, QObject* parent = nullptr);

  // The lyrics file for `audio`, if there is one.
  std::optional<QString> find(const std::filesystem::path& audio) const;
  bool has_lyrics(const std::filesystem::path& audio) const { return find(audio).has_value(); }
  // Saves LRC text for `audio`; returns the file written, or nothing if it couldn't be.
  std::optional<QString> save(const std::filesystem::path& audio, const QString& lrc);
  // Moves every lyrics file for `audio` to the trash (deleting where there's no trash).
  // Returns how many were removed.
  int remove(const std::filesystem::path& audio);

  // Queues LRCLIB lookups (one request at a time). Tracks that already have lyrics, or are
  // already queued, are skipped. Sends title, artist, album and duration to lrclib.net.
  void fetch(const std::vector<const Track*>& tracks);
  bool busy() const { return active_.has_value() || !queue_.empty(); }

 signals:
  // One track's lookup ended: `found` means lyrics were saved (and `find()` now returns them).
  void fetched(bh::TrackId track, bool found, const QString& message);
  // A bulk run progressed; `done == total` when the queue is empty.
  void progress(int done, int total, int found);

 private:
  struct Request {
    TrackId id;
    std::filesystem::path path;
    QString title, artist, album;
    std::chrono::milliseconds duration{0};
  };
  QString cache_file(const std::filesystem::path& audio) const;
  void start_next();
  void finish(const Request& r, bool found, const QString& message);

  std::filesystem::path cache_dir_;
  QNetworkAccessManager network_;
  std::deque<Request> queue_;
  std::optional<Request> active_;
  QPointer<QNetworkReply> reply_;
  int batch_total_ = 0, batch_done_ = 0, batch_found_ = 0;
};

}  // namespace bh::ui
