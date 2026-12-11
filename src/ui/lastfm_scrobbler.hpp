#pragma once

#include <QObject>
#include <QMap>
#include <QNetworkAccessManager>
#include <QSettings>
#include <QString>
#include <QUrl>

#include <functional>

#include "core/model/track.hpp"

namespace bh::ui {

// Last.fm Web Services client. API credentials and the authorized session are kept in QSettings.
class LastFmScrobbler : public QObject {
  Q_OBJECT
 public:
  explicit LastFmScrobbler(QSettings& settings);
  QString api_key() const;
  QString api_secret() const;
  QString username() const;
  bool connected() const;
  bool enabled() const;
  void set_enabled(bool on);
  void set_credentials(QString key, QString secret);
  void begin_authorization();
  void finish_authorization();
  void send_now_playing(const Track& track);
  void scrobble(const Track& track, qint64 timestamp);

 signals:
  void authorization_url_ready(QUrl url);
  void authorization_finished(bool success, QString message);
  void request_failed(QString message);

 private:
  void post(QMap<QString, QString> params, bool authenticated,
            std::function<void(QByteArray)> success);
  QSettings& settings_;
  QNetworkAccessManager network_;
};

}  // namespace bh::ui
