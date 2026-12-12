#include "ui/lyrics_service.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>

#include "core/model/track.hpp"
#include "ui/qt_util.hpp"

namespace bh::ui {

namespace {

QStringList sidecars(const std::filesystem::path& audio) {
  const QFileInfo info(from_path(audio));
  return {info.dir().filePath(info.completeBaseName()) + ".lrc", from_path(audio) + ".lrc"};
}

QNetworkRequest lrclib_request(const QString& endpoint, const QUrlQuery& query) {
  QUrl url(QStringLiteral("https://lrclib.net/api/") + endpoint);
  url.setQuery(query);
  QNetworkRequest request(url);
  request.setRawHeader("User-Agent", "BeatHive/0.1 (desktop music player)");
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setTransferTimeout(15000);
  return request;
}

}  // namespace

LyricsService::LyricsService(std::filesystem::path cache_dir, QObject* parent)
    : QObject(parent), cache_dir_(std::move(cache_dir)) {}

QString LyricsService::cache_file(const std::filesystem::path& audio) const {
  const QByteArray key = QCryptographicHash::hash(from_path(audio).toUtf8(), QCryptographicHash::Sha1).toHex();
  return QDir(from_path(cache_dir_)).filePath(QString::fromLatin1(key) + ".lrc");
}

std::optional<QString> LyricsService::find(const std::filesystem::path& audio) const {
  if (audio.empty()) return std::nullopt;
  QStringList candidates = sidecars(audio);
  candidates << cache_file(audio);
  for (const QString& path : candidates)
    if (QFileInfo(path).isFile()) return path;
  return std::nullopt;
}

std::optional<QString> LyricsService::save(const std::filesystem::path& audio, const QString& lrc) {
  if (audio.empty()) return std::nullopt;
  const QByteArray data = lrc.toUtf8();
  auto write = [&](const QString& path) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
  };
  if (const QString beside = sidecars(audio).front(); write(beside)) return beside;
  QDir().mkpath(from_path(cache_dir_));
  if (const QString cached = cache_file(audio); write(cached)) return cached;
  return std::nullopt;
}

int LyricsService::remove(const std::filesystem::path& audio) {
  if (audio.empty()) return 0;
  QStringList candidates = sidecars(audio);
  candidates << cache_file(audio);
  int removed = 0;
  for (const QString& path : candidates) {
    if (!QFileInfo(path).isFile()) continue;
    if (QFile::moveToTrash(path) || QFile::remove(path)) ++removed;
  }
  return removed;
}

void LyricsService::fetch(const std::vector<const Track*>& tracks) {
  if (!busy()) batch_total_ = batch_done_ = batch_found_ = 0;
  for (const Track* t : tracks) {
    if (!t) continue;
    const bool queued = (active_ && active_->id == t->id) ||
                        std::any_of(queue_.begin(), queue_.end(), [&](const Request& r) { return r.id == t->id; });
    if (queued) continue;
    Request r{t->id, t->file.path,
              t->tags.title.empty() ? from_path(t->file.path.stem()) : qs(t->tags.title),
              qs(t->tags.artist_display()), qs(t->tags.album), t->audio.duration};
    ++batch_total_;
    if (has_lyrics(r.path)) {  // nothing to do; still reported so callers can update
      ++batch_done_;
      ++batch_found_;
      emit fetched(r.id, true, tr("Lyrics already saved"));
      continue;
    }
    if (r.title.isEmpty() || r.artist.isEmpty()) {
      ++batch_done_;
      emit fetched(r.id, false, tr("LRCLIB needs a title and an artist to search."));
      continue;
    }
    queue_.push_back(std::move(r));
  }
  emit progress(batch_done_, batch_total_, batch_found_);
  if (!active_) start_next();
}

void LyricsService::start_next() {
  if (queue_.empty()) return;
  active_ = std::move(queue_.front());
  queue_.pop_front();
  const Request r = *active_;

  // First an exact match on title, artist, album and duration; failing that, a looser search.
  QUrlQuery exact;
  exact.addQueryItem("track_name", r.title);
  exact.addQueryItem("artist_name", r.artist);
  if (!r.album.isEmpty()) exact.addQueryItem("album_name", r.album);
  if (r.duration.count() > 0)
    exact.addQueryItem("duration", QString::number(static_cast<double>(r.duration.count()) / 1000.0, 'f', 0));
  reply_ = network_.get(lrclib_request("get", exact));
  connect(reply_.data(), &QNetworkReply::finished, this, [this, r, reply = reply_.data()] {
    reply->deleteLater();
    const auto error = reply->error();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString synced = QJsonDocument::fromJson(reply->readAll()).object().value("syncedLyrics").toString();
    if (error == QNetworkReply::NoError && !synced.trimmed().isEmpty()) {
      const auto saved = save(r.path, synced);
      return finish(r, saved.has_value(), saved ? tr("Lyrics saved") : tr("Found lyrics, but couldn't save them."));
    }
    if (error != QNetworkReply::NoError && status != 404)
      return finish(r, false, tr("Could not reach LRCLIB: %1").arg(reply->errorString()));

    QUrlQuery loose;
    loose.addQueryItem("track_name", r.title);
    loose.addQueryItem("artist_name", r.artist);
    reply_ = network_.get(lrclib_request("search", loose));
    connect(reply_.data(), &QNetworkReply::finished, this, [this, r, search = reply_.data()] {
      search->deleteLater();
      if (search->error() != QNetworkReply::NoError)
        return finish(r, false, tr("Could not reach LRCLIB: %1").arg(search->errorString()));
      const auto results = QJsonDocument::fromJson(search->readAll()).array();
      // Prefer the result closest in length, so a live or extended version doesn't win.
      QString best;
      double best_gap = 1e9;
      for (const auto& value : results) {
        const auto item = value.toObject();
        const QString lrc = item.value("syncedLyrics").toString();
        if (lrc.trimmed().isEmpty()) continue;
        const double gap = r.duration.count() > 0
                               ? std::abs(item.value("duration").toDouble() - static_cast<double>(r.duration.count()) / 1000.0)
                               : 0.0;
        if (gap < best_gap) best_gap = gap, best = lrc;
      }
      if (best.isEmpty() || best_gap > 8.0) return finish(r, false, tr("LRCLIB has no timed lyrics for this track."));
      const auto saved = save(r.path, best);
      finish(r, saved.has_value(), saved ? tr("Lyrics saved") : tr("Found lyrics, but couldn't save them."));
    });
  });
}

void LyricsService::finish(const Request& r, bool found, const QString& message) {
  active_.reset();
  reply_.clear();
  ++batch_done_;
  if (found) ++batch_found_;
  emit fetched(r.id, found, message);
  emit progress(batch_done_, batch_total_, batch_found_);
  start_next();
}

}  // namespace bh::ui
