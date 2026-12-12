#pragma once
#include <QNetworkAccessManager>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QTimer>

namespace bh::ui {

// Checks GitHub for a newer BeatHive release, downloads the package for this platform in the
// background, and installs it on request:
//   Arch Linux (/usr/bin/beathive from the pacman package): `sudo -S pacman -U` with the password the
//     user types into BeatHive (many desktops, e.g. Hyprland, have no polkit agent to ask for it)
//   Windows (the zip): a small script replaces the files once BeatHive has exited, then restarts it
// Development builds (no version compiled in) never update.
class Updater : public QObject {
  Q_OBJECT
 public:
  explicit Updater(QSettings& settings, QObject* parent = nullptr);

  static QString current_version();  // "0.1.26", or "" in development builds
  static bool newer(const QString& candidate, const QString& current);  // "v0.1.27" > "0.1.26"
  bool supported() const;            // this install can update itself

  bool automatic() const;
  void set_automatic(bool on);
  void check(bool user_asked);
  bool ready() const { return !package_.isEmpty(); }
  QString ready_version() const { return ready_version_; }
  // Whether install() needs the user's password (Linux: for sudo).
  bool needs_password() const;
  // Installs the downloaded update without blocking; installFinished() reports the outcome. On
  // success the new version is already set to start, so the app should quit.
  void install(QString password = {});
  bool installing() const { return installing_; }

 signals:
  void checking();
  void upToDate();                          // only after a check the user asked for
  void downloading(QString version);
  void updateReady(QString version);
  void failed(QString message, bool user_asked);
  void installFinished(bool ok, QString error, bool wrong_password);

 private:
  void download(const QString& version, const QString& url, const QString& name, bool user_asked);
  QSettings& settings_;
  QNetworkAccessManager network_;
  QTimer timer_;
  bool busy_ = false;
  bool installing_ = false;
  QString package_, ready_version_;
};

}  // namespace bh::ui
