#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

class QNetworkReply;
class QTimer;
class QUrl;

namespace bh::ui {

// Looks an album's front cover up online: MusicBrainz finds the album, the Cover Art Archive
// serves its picture. One lookup at a time. Only the album title and artist are sent, and only
// when the user asks.
class OnlineCoverService : public QObject {
  Q_OBJECT
 public:
  explicit OnlineCoverService(QObject* parent = nullptr);

  void find(const QString& artist, const QString& album);
  void cancel();
  bool busy() const { return busy_; }

 signals:
  // `image` is the downloaded file as served (JPEG or PNG); `title` names the album it belongs to.
  void found(const QByteArray& image, const QString& title);
  void failed(const QString& message);  // not emitted after cancel()

 private:
  void search(const QUrl& url, int attempt);
  void try_next();
  void finish_failed(const QString& message);

  struct Hit {
    QString id, title, artist;
  };
  QNetworkAccessManager network_;
  QPointer<QNetworkReply> reply_;
  QPointer<QTimer> retry_;
  QList<Hit> hits_;
  bool busy_ = false;
};

}  // namespace bh::ui
