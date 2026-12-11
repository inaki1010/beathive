#include "ui/lastfm_scrobbler.hpp"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>

namespace bh::ui {
namespace {
constexpr auto kEndpoint = "https://ws.audioscrobbler.com/2.0/";

QString signature(const QMap<QString, QString>& params, const QString& secret) {
  QByteArray input;
  for (auto it = params.cbegin(); it != params.cend(); ++it) {
    if (it.key() == "format" || it.key() == "callback" || it.key() == "api_sig") continue;
    input += it.key().toUtf8();
    input += it.value().toUtf8();
  }
  input += secret.toUtf8();
  return QString::fromLatin1(QCryptographicHash::hash(input, QCryptographicHash::Md5).toHex());
}

QStringList artists_of(const TagData& tags) {
  QStringList artists;
  const auto& names = tags.artists.empty() ? tags.album_artists : tags.artists;
  for (const auto& artist : names) {
    auto value = QString::fromUtf8(artist).trimmed();
    if (!value.isEmpty()) artists.push_back(value);
  }
  return artists;
}
}  // namespace

LastFmScrobbler::LastFmScrobbler(QSettings& settings) : settings_(settings) {}
QString LastFmScrobbler::api_key() const { return settings_.value("lastfm/api_key").toString(); }
QString LastFmScrobbler::api_secret() const { return settings_.value("lastfm/api_secret").toString(); }
QString LastFmScrobbler::username() const { return settings_.value("lastfm/username").toString(); }
bool LastFmScrobbler::connected() const { return !settings_.value("lastfm/session_key").toString().isEmpty(); }
bool LastFmScrobbler::enabled() const { return settings_.value("lastfm/enabled", false).toBool(); }
void LastFmScrobbler::set_enabled(bool on) { settings_.setValue("lastfm/enabled", on); settings_.sync(); }

void LastFmScrobbler::set_credentials(QString key, QString secret) {
  settings_.setValue("lastfm/api_key", key.trimmed());
  settings_.setValue("lastfm/api_secret", secret.trimmed());
  settings_.remove("lastfm/session_key");
  settings_.remove("lastfm/username");
  settings_.sync();
}

void LastFmScrobbler::post(QMap<QString, QString> params, bool authenticated,
                           std::function<void(QByteArray)> success) {
  params.insert("api_key", api_key());
  if (authenticated) params.insert("sk", settings_.value("lastfm/session_key").toString());
  params.insert("api_sig", signature(params, api_secret()));
  params.insert("format", "json");
  QUrlQuery body;
  for (auto it = params.cbegin(); it != params.cend(); ++it) body.addQueryItem(it.key(), it.value());
  QNetworkRequest request{QUrl(kEndpoint)};
  request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
  auto* reply = network_.post(request, body.toString(QUrl::FullyEncoded).toUtf8());
  connect(reply, &QNetworkReply::finished, this, [this, reply, success = std::move(success)] {
    const QByteArray data = reply->readAll();
    const auto network_error = reply->error();
    const QString error = reply->errorString();
    reply->deleteLater();
    if (network_error != QNetworkReply::NoError) {
      emit request_failed(tr("Last.fm request failed: %1").arg(error));
      return;
    }
    const auto json = QJsonDocument::fromJson(data);
    const auto root = json.object();
    if (root.contains("error")) {
      emit request_failed(tr("Last.fm error %1: %2").arg(root.value("error").toInt()).arg(root.value("message").toString()));
      return;
    }
    success(data);
  });
}

void LastFmScrobbler::begin_authorization() {
  if (api_key().isEmpty() || api_secret().isEmpty()) {
    emit authorization_finished(false, tr("Enter your Last.fm API key and shared secret first."));
    return;
  }
  post({{"method", "auth.getToken"}}, false, [this](QByteArray data) {
    const auto token = QJsonDocument::fromJson(data).object().value("token").toString();
    if (token.isEmpty()) {
      emit authorization_finished(false, tr("Last.fm did not return an authorization token."));
      return;
    }
    settings_.setValue("lastfm/pending_token", token);
    QUrl url("https://www.last.fm/api/auth/");
    QUrlQuery query;
    query.addQueryItem("api_key", api_key());
    query.addQueryItem("token", token);
    url.setQuery(query);
    emit authorization_url_ready(url);
  });
}

void LastFmScrobbler::finish_authorization() {
  const QString token = settings_.value("lastfm/pending_token").toString();
  if (token.isEmpty()) {
    emit authorization_finished(false, tr("Start authorization first."));
    return;
  }
  post({{"method", "auth.getSession"}, {"token", token}}, false, [this](QByteArray data) {
    const auto session = QJsonDocument::fromJson(data).object().value("session").toObject();
    const QString key = session.value("key").toString();
    if (key.isEmpty()) {
      emit authorization_finished(false, tr("Last.fm did not return a session key. Approve access in your browser, then try again."));
      return;
    }
    settings_.setValue("lastfm/session_key", key);
    settings_.setValue("lastfm/username", session.value("name").toString());
    settings_.remove("lastfm/pending_token");
    settings_.sync();
    emit authorization_finished(true, tr("Connected as %1").arg(username()));
  });
}

void LastFmScrobbler::send_now_playing(const Track& track) {
  const auto artists = artists_of(track.tags);
  if (!enabled() || !connected() || artists.isEmpty() || track.tags.title.empty()) return;
  QMap<QString, QString> p{{"method", "track.updateNowPlaying"},
                           {"artist", artists.join("; ")},
                           {"track", QString::fromUtf8(track.tags.title)},
                           {"duration", QString::number(track.audio.duration.count() / 1000)}};
  if (!track.tags.album.empty()) p.insert("album", QString::fromUtf8(track.tags.album));
  if (track.tags.track_no) p.insert("trackNumber", QString::number(*track.tags.track_no));
  post(std::move(p), true, [](QByteArray) {});
}

void LastFmScrobbler::scrobble(const Track& track, qint64 timestamp) {
  const auto artists = artists_of(track.tags);
  if (!enabled() || !connected() || artists.isEmpty() || track.tags.title.empty() || track.audio.duration <= std::chrono::seconds(30)) return;
  QMap<QString, QString> p{{"method", "track.scrobble"},
                           {"artist[0]", artists.join("; ")},
                           {"track[0]", QString::fromUtf8(track.tags.title)},
                           {"timestamp[0]", QString::number(timestamp)},
                           {"duration[0]", QString::number(track.audio.duration.count() / 1000)}};
  if (!track.tags.album.empty()) p.insert("album[0]", QString::fromUtf8(track.tags.album));
  if (track.tags.track_no) p.insert("trackNumber[0]", QString::number(*track.tags.track_no));
  post(std::move(p), true, [](QByteArray) {});
}

}  // namespace bh::ui
