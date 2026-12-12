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

LastFmScrobbler::LastFmScrobbler(QSettings& settings) : settings_(settings) {
  poll_timer_.setInterval(3000);
  connect(&poll_timer_, &QTimer::timeout, this, &LastFmScrobbler::poll_session);
}

// A key stored by older builds (users entered their own) stays in use while its session lasts:
// Last.fm session keys are bound to the API key that created them.
QString LastFmScrobbler::api_key() const {
  const QString stored = settings_.value("lastfm/api_key").toString();
  return stored.isEmpty() ? QStringLiteral(BH_LASTFM_API_KEY) : stored;
}
QString LastFmScrobbler::api_secret() const {
  const QString stored = settings_.value("lastfm/api_secret").toString();
  return stored.isEmpty() ? QStringLiteral(BH_LASTFM_API_SECRET) : stored;
}
bool LastFmScrobbler::available() const { return !api_key().isEmpty() && !api_secret().isEmpty(); }
QString LastFmScrobbler::username() const { return settings_.value("lastfm/username").toString(); }
bool LastFmScrobbler::connected() const { return !settings_.value("lastfm/session_key").toString().isEmpty(); }
bool LastFmScrobbler::enabled() const { return settings_.value("lastfm/enabled", false).toBool(); }
void LastFmScrobbler::set_enabled(bool on) { settings_.setValue("lastfm/enabled", on); settings_.sync(); }
bool LastFmScrobbler::sync_hearts() const { return settings_.value("lastfm/sync_hearts", true).toBool(); }
void LastFmScrobbler::set_sync_hearts(bool on) { settings_.setValue("lastfm/sync_hearts", on); }

LastFmScrobbler::ScrobbleRule LastFmScrobbler::rule() const {
  ScrobbleRule r;
  r.by_percent = settings_.value("lastfm/scrobble_by_percent", true).toBool();
  r.percent = std::clamp(settings_.value("lastfm/scrobble_percent", 50).toInt(), kMinPercent, kMaxPercent);
  r.by_time = settings_.value("lastfm/scrobble_by_time", true).toBool();
  r.minutes = std::clamp(settings_.value("lastfm/scrobble_minutes", 4).toInt(), kMinMinutes, kMaxMinutes);
  return r;
}

void LastFmScrobbler::set_rule(ScrobbleRule r) {
  settings_.setValue("lastfm/scrobble_by_percent", r.by_percent);
  settings_.setValue("lastfm/scrobble_percent", std::clamp(r.percent, kMinPercent, kMaxPercent));
  settings_.setValue("lastfm/scrobble_by_time", r.by_time);
  settings_.setValue("lastfm/scrobble_minutes", std::clamp(r.minutes, kMinMinutes, kMaxMinutes));
}

std::optional<std::chrono::milliseconds> LastFmScrobbler::scrobble_point(std::chrono::milliseconds duration) const {
  if (duration <= std::chrono::seconds(30)) return std::nullopt;  // Last.fm ignores short tracks
  ScrobbleRule r = rule();
  if (!r.by_percent && !r.by_time) r.by_percent = true;  // nothing ticked: fall back to the percentage
  std::optional<std::chrono::milliseconds> at;
  if (r.by_percent) at = duration * r.percent / 100;
  if (r.by_time) {
    const std::chrono::milliseconds t = std::chrono::minutes(r.minutes);
    if (t <= duration && (!at || t < *at)) at = t;
  }
  return at;
}

void LastFmScrobbler::post(QMap<QString, QString> params, bool authenticated,
                           std::function<void(QByteArray)> success, Failure failure) {
  params.insert("api_key", api_key());
  if (authenticated) params.insert("sk", settings_.value("lastfm/session_key").toString());
  params.insert("api_sig", signature(params, api_secret()));
  params.insert("format", "json");
  QUrlQuery body;
  for (auto it = params.cbegin(); it != params.cend(); ++it) body.addQueryItem(it.key(), it.value());
  QNetworkRequest request{QUrl(kEndpoint)};
  request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
  auto* reply = network_.post(request, body.toString(QUrl::FullyEncoded).toUtf8());
  connect(reply, &QNetworkReply::finished, this,
          [this, reply, success = std::move(success), failure = std::move(failure)] {
    const QByteArray data = reply->readAll();
    const auto network_error = reply->error();
    const QString error = reply->errorString();
    reply->deleteLater();
    // Last.fm answers API errors with HTTP 4xx and a JSON body, so read the body first.
    const auto root = QJsonDocument::fromJson(data).object();
    if (root.contains("error")) {
      const int code = root.value("error").toInt();
      const QString message = root.value("message").toString();
      if (failure) failure(code, message);
      else emit request_failed(tr("Last.fm error %1: %2").arg(code).arg(message));
      return;
    }
    if (network_error != QNetworkReply::NoError) {
      if (failure) failure(-1, error);
      else emit request_failed(tr("Last.fm request failed: %1").arg(error));
      return;
    }
    success(data);
  });
}

void LastFmScrobbler::connect_account() {
  if (!available()) {
    emit authorization_finished(false, tr("This build of BeatHive has no Last.fm API key."));
    return;
  }
  stop_polling();
  pending_token_ = QStringLiteral("…");  // connecting() is true while the token request is out
  emit state_changed();
  post({{"method", "auth.getToken"}}, false, [this](QByteArray data) {
    const auto token = QJsonDocument::fromJson(data).object().value("token").toString();
    if (token.isEmpty()) {
      stop_polling();
      emit authorization_finished(false, tr("Last.fm did not return an authorization token."));
      return;
    }
    pending_token_ = token;
    polls_left_ = 100;  // ~5 minutes at one poll every 3 seconds
    poll_timer_.start();
    QUrl url("https://www.last.fm/api/auth/");
    QUrlQuery query;
    query.addQueryItem("api_key", api_key());
    query.addQueryItem("token", token);
    url.setQuery(query);
    emit authorization_url_ready(url);
  }, [this](int, const QString& message) {
    stop_polling();
    emit authorization_finished(false, tr("Could not reach Last.fm: %1").arg(message));
  });
}

void LastFmScrobbler::poll_session() {
  if (poll_in_flight_ || pending_token_.isEmpty()) return;
  if (polls_left_-- <= 0) {
    stop_polling();
    emit authorization_finished(false, tr("Timed out waiting for approval on Last.fm. Try connecting again."));
    return;
  }
  poll_in_flight_ = true;
  const QString token = pending_token_;
  post({{"method", "auth.getSession"}, {"token", token}}, false, [this, token](QByteArray data) {
    poll_in_flight_ = false;
    if (token != pending_token_) return;  // cancelled or restarted meanwhile
    const auto session = QJsonDocument::fromJson(data).object().value("session").toObject();
    const QString key = session.value("key").toString();
    if (key.isEmpty()) return;  // try again on the next tick
    stop_polling();
    settings_.setValue("lastfm/session_key", key);
    settings_.setValue("lastfm/username", session.value("name").toString());
    settings_.setValue("lastfm/enabled", true);  // connecting is the opt-in
    settings_.sync();
    emit state_changed();
    emit authorization_finished(true, tr("Connected as %1").arg(username()));
  }, [this, token](int code, const QString& message) {
    poll_in_flight_ = false;
    if (token != pending_token_) return;
    if (code == 14 || code == -1) return;  // not approved yet / transient network error: keep waiting
    stop_polling();
    emit authorization_finished(false, tr("Last.fm authorization failed: %1").arg(message));
  });
}

void LastFmScrobbler::stop_polling() {
  poll_timer_.stop();
  const bool was = connecting();
  pending_token_.clear();
  if (was) emit state_changed();
}

void LastFmScrobbler::cancel_connect() { stop_polling(); }

void LastFmScrobbler::disconnect_account() {
  stop_polling();
  for (const char* key : {"lastfm/session_key", "lastfm/username", "lastfm/api_key", "lastfm/api_secret",
                          "lastfm/pending_token"})
    settings_.remove(key);
  settings_.sync();
  emit state_changed();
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

void LastFmScrobbler::love(const Track& track, bool loved) {
  const auto artists = artists_of(track.tags);
  if (!connected() || !sync_hearts() || artists.isEmpty() || track.tags.title.empty()) return;
  post({{"method", loved ? "track.love" : "track.unlove"},
        {"artist", artists.join("; ")},  // the same artist string scrobbles use, so they match
        {"track", QString::fromUtf8(track.tags.title)}},
       true, [](QByteArray) {});
}

void LastFmScrobbler::scrobble(const Track& track, qint64 timestamp) {
  const auto artists = artists_of(track.tags);
  if (!enabled() || !connected() || artists.isEmpty() || track.tags.title.empty() || !scrobble_point(track.audio.duration)) return;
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
