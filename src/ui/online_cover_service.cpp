#include "ui/online_cover_service.hpp"

#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

namespace bh::ui {

namespace {

QNetworkRequest make_request(const QUrl& url) {
  QNetworkRequest request(url);
  request.setRawHeader("User-Agent", "BeatHive/0.1 (desktop music player)");
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setTransferTimeout(20000);
  return request;
}

// A value inside "double quotes" in a Lucene query.
QString lucene_quote(QString s) {
  s.replace('\\', "\\\\");
  s.replace('"', "\\\"");
  return '"' + s + '"';
}

constexpr int kMaxHits = 5;
// MusicBrainz answers 503 (or 429) when it is busy or a client is too quick; it clears within seconds.
constexpr int kMaxRetries = 3;

}  // namespace

OnlineCoverService::OnlineCoverService(QObject* parent) : QObject(parent) {}

void OnlineCoverService::cancel() {
  busy_ = false;
  hits_.clear();
  if (retry_) retry_->deleteLater();
  retry_.clear();
  if (reply_) {
    reply_->disconnect(this);
    reply_->abort();
    reply_->deleteLater();
  }
  reply_.clear();
}

void OnlineCoverService::finish_failed(const QString& message) {
  busy_ = false;
  hits_.clear();
  reply_.clear();
  emit failed(message);
}

void OnlineCoverService::find(const QString& artist, const QString& album) {
  cancel();
  busy_ = true;
  QString query = QStringLiteral("releasegroup:") + lucene_quote(album);
  if (!artist.isEmpty()) query += QStringLiteral(" AND artist:") + lucene_quote(artist);
  QUrl url(QStringLiteral("https://musicbrainz.org/ws/2/release-group/"));
  QUrlQuery q;
  q.addQueryItem("query", query);
  q.addQueryItem("fmt", "json");
  q.addQueryItem("limit", QString::number(kMaxHits));
  url.setQuery(q);
  search(url, 0);
}

void OnlineCoverService::search(const QUrl& url, int attempt) {
  reply_ = network_.get(make_request(url));
  connect(reply_.data(), &QNetworkReply::finished, this, [this, url, attempt, reply = reply_.data()] {
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if ((status == 503 || status == 429) && attempt < kMaxRetries) {
      reply_.clear();
      retry_ = new QTimer(this);
      retry_->setSingleShot(true);
      connect(retry_.data(), &QTimer::timeout, this, [this, url, attempt] {
        retry_->deleteLater();
        search(url, attempt + 1);
      });
      retry_->start(1500 * (attempt + 1));
      return;
    }
    if (reply->error() != QNetworkReply::NoError)
      return finish_failed(status == 503 || status == 429
                               ? tr("MusicBrainz is busy right now. Try again in a minute.")
                               : tr("Couldn't reach MusicBrainz: %1").arg(reply->errorString()));
    hits_.clear();
    const auto groups = QJsonDocument::fromJson(reply->readAll()).object().value("release-groups").toArray();
    for (const auto& value : groups) {
      const auto g = value.toObject();
      if (g.value("score").toInt() < 80) continue;  // a weak match would put the wrong cover on the album
      Hit hit;
      hit.id = g.value("id").toString();
      hit.title = g.value("title").toString();
      const auto credit = g.value("artist-credit").toArray();
      for (const auto& c : credit) hit.artist += c.toObject().value("name").toString() + c.toObject().value("joinphrase").toString();
      if (!hit.id.isEmpty()) hits_.push_back(std::move(hit));
    }
    if (hits_.isEmpty()) return finish_failed(tr("MusicBrainz doesn't know an album that matches."));
    try_next();
  });
}

void OnlineCoverService::try_next() {
  if (hits_.isEmpty()) return finish_failed(tr("None of the matching albums has a cover on the Cover Art Archive."));
  const Hit hit = hits_.takeFirst();
  reply_ = network_.get(make_request(QUrl(QStringLiteral("https://coverartarchive.org/release-group/%1/front-1200").arg(hit.id))));
  connect(reply_.data(), &QNetworkReply::finished, this, [this, hit, reply = reply_.data()] {
    reply->deleteLater();
    const QByteArray data = reply->readAll();
    // 404 means this album has no front cover: go on to the next match.
    if (reply->error() != QNetworkReply::NoError || QImage::fromData(data).isNull()) {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      if (reply->error() == QNetworkReply::NoError || status == 404 || status == 400) return try_next();
      return finish_failed(tr("Couldn't download the cover: %1").arg(reply->errorString()));
    }
    busy_ = false;
    reply_.clear();
    hits_.clear();
    emit found(data, hit.artist.isEmpty() ? hit.title : hit.artist + QStringLiteral(" – ") + hit.title);
  });
}

}  // namespace bh::ui
