#pragma once

#include <QObject>
#include <QMap>
#include <QNetworkAccessManager>
#include <QSettings>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <functional>

#include "core/model/track.hpp"

namespace bh::ui {

// Last.fm Web Services client. BeatHive's own API key is compiled in (BH_LASTFM_API_KEY /
// BH_LASTFM_API_SECRET at configure time); users only approve BeatHive on last.fm. The session
// key that approval yields is kept in QSettings.
class LastFmScrobbler : public QObject {
  Q_OBJECT
 public:
  explicit LastFmScrobbler(QSettings& settings);
  // False when this build has no Last.fm API key compiled in and no legacy key is stored.
  bool available() const;
  QString username() const;
  bool connected() const;
  bool connecting() const { return !pending_token_.isEmpty(); }
  bool enabled() const;
  void set_enabled(bool on);

  // Requests a token, emits authorization_url_ready for the browser, then polls until the user
  // approves BeatHive on last.fm (or gives up after a few minutes).
  void connect_account();
  void cancel_connect();
  void disconnect_account();

  void send_now_playing(const Track& track);
  void scrobble(const Track& track, qint64 timestamp);
  // Hearts (or un-hearts) the track on Last.fm. Does nothing unless an account is connected.
  void love(const Track& track, bool loved);

 signals:
  void authorization_url_ready(QUrl url);
  void authorization_finished(bool success, QString message);
  void state_changed();
  void request_failed(QString message);

 private:
  using Failure = std::function<void(int code, QString message)>;
  QString api_key() const;
  QString api_secret() const;
  void poll_session();
  void stop_polling();
  void post(QMap<QString, QString> params, bool authenticated, std::function<void(QByteArray)> success,
            Failure failure = {});
  QSettings& settings_;
  QNetworkAccessManager network_;
  QTimer poll_timer_;
  QString pending_token_;
  int polls_left_ = 0;
  bool poll_in_flight_ = false;
};

}  // namespace bh::ui
