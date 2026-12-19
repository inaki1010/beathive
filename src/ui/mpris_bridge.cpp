#include "ui/mpris_bridge.hpp"

#ifdef BH_HAS_MPRIS

#include <QCoreApplication>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QUrl>

#include <algorithm>

#include "core/util/paths.hpp"

namespace bh::ui {

class MprisRootAdaptor final : public QDBusAbstractAdaptor {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")
  Q_PROPERTY(bool CanQuit READ canQuit CONSTANT)
  Q_PROPERTY(bool CanRaise READ canRaise CONSTANT)
  Q_PROPERTY(bool HasTrackList READ hasTrackList CONSTANT)
  Q_PROPERTY(QString Identity READ identity CONSTANT)
  Q_PROPERTY(QString DesktopEntry READ desktopEntry CONSTANT)
  Q_PROPERTY(QStringList SupportedUriSchemes READ supportedUriSchemes CONSTANT)
  Q_PROPERTY(QStringList SupportedMimeTypes READ supportedMimeTypes CONSTANT)
 public:
  explicit MprisRootAdaptor(MprisBridge* parent) : QDBusAbstractAdaptor(parent), bridge_(parent) {}
  bool canQuit() const { return false; }
  bool canRaise() const { return true; }
  bool hasTrackList() const { return false; }
  QString identity() const { return QStringLiteral("BeatHive"); }
  QString desktopEntry() const { return QStringLiteral("beathive"); }
  QStringList supportedUriSchemes() const { return {}; }
  QStringList supportedMimeTypes() const { return {}; }
 public slots:
  void Raise() { if (bridge_->callbacks_.raise) bridge_->callbacks_.raise(); }
  void Quit() {}
 private:
  MprisBridge* bridge_;
};

class MprisPlayerAdaptor final : public QDBusAbstractAdaptor {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")
  Q_PROPERTY(QString PlaybackStatus READ playbackStatus)
  Q_PROPERTY(QString LoopStatus READ loopStatus WRITE setLoopStatus)
  Q_PROPERTY(double Rate READ rate WRITE setRate)
  Q_PROPERTY(bool Shuffle READ shuffle WRITE setShuffle)
  Q_PROPERTY(QVariantMap Metadata READ metadata)
  Q_PROPERTY(qlonglong Position READ position)
  Q_PROPERTY(double Volume READ volume WRITE setVolume)
  Q_PROPERTY(double MinimumRate READ minimumRate CONSTANT)
  Q_PROPERTY(double MaximumRate READ maximumRate CONSTANT)
  Q_PROPERTY(bool CanGoNext READ canGoNext)
  Q_PROPERTY(bool CanGoPrevious READ canGoPrevious)
  Q_PROPERTY(bool CanPlay READ canPlay CONSTANT)
  Q_PROPERTY(bool CanPause READ canPause CONSTANT)
  Q_PROPERTY(bool CanSeek READ canSeek)
  Q_PROPERTY(bool CanControl READ canControl CONSTANT)
 public:
  explicit MprisPlayerAdaptor(MprisBridge* parent) : QDBusAbstractAdaptor(parent), bridge_(parent) {}
  QString playbackStatus() const { return bridge_->playback_status_; }
  QString loopStatus() const { return bridge_->loop_status_; }
  void setLoopStatus(const QString& value) {
    if (!bridge_->callbacks_.set_repeat) return;
    if (value == "Track") bridge_->callbacks_.set_repeat(RepeatMode::One);
    else if (value == "Playlist") bridge_->callbacks_.set_repeat(RepeatMode::All);
    else if (value == "None") bridge_->callbacks_.set_repeat(RepeatMode::Off);
  }
  double rate() const { return 1.0; }
  void setRate(double) {}  // BeatHive currently supports normal speed only.
  bool shuffle() const { return bridge_->shuffle_; }
  void setShuffle(bool value) { if (bridge_->callbacks_.set_shuffle) bridge_->callbacks_.set_shuffle(value); }
  QVariantMap metadata() const { return bridge_->metadata_; }
  qlonglong position() const { return bridge_->position_us_; }
  double volume() const { return bridge_->volume_; }
  void setVolume(double value) { if (bridge_->callbacks_.set_volume) bridge_->callbacks_.set_volume(value); }
  double minimumRate() const { return 1.0; }
  double maximumRate() const { return 1.0; }
  bool canGoNext() const { return true; }
  bool canGoPrevious() const { return true; }
  bool canPlay() const { return true; }
  bool canPause() const { return true; }
  bool canSeek() const { return bridge_->duration_.count() > 0; }
  bool canControl() const { return true; }
 public slots:
  void Next() { if (bridge_->callbacks_.next) bridge_->callbacks_.next(); }
  void Previous() { if (bridge_->callbacks_.previous) bridge_->callbacks_.previous(); }
  void Pause() { if (bridge_->callbacks_.pause) bridge_->callbacks_.pause(); }
  void PlayPause() { if (bridge_->callbacks_.play_pause) bridge_->callbacks_.play_pause(); }
  void Stop() { if (bridge_->callbacks_.stop) bridge_->callbacks_.stop(); }
  void Play() { if (bridge_->callbacks_.play) bridge_->callbacks_.play(); }
  void Seek(qlonglong offset_us) {
    const auto target = std::chrono::milliseconds{std::max<qlonglong>(0, bridge_->position_us_ / 1000 + offset_us / 1000)};
    if (bridge_->callbacks_.seek) bridge_->callbacks_.seek(std::min(target, bridge_->duration_));
  }
  void SetPosition(const QDBusObjectPath& track_id, qlonglong position_us) {
    if (track_id.path() != bridge_->metadata_.value("mpris:trackid").value<QDBusObjectPath>().path()) return;
    const auto pos = std::chrono::milliseconds{std::max<qlonglong>(0, position_us / 1000)};
    if (bridge_->callbacks_.seek) bridge_->callbacks_.seek(std::min(pos, bridge_->duration_));
  }
  void OpenUri(const QString&) {}
 signals:
  void Seeked(qlonglong Position);
 private:
  MprisBridge* bridge_;
};

MprisBridge::MprisBridge(MprisCallbacks callbacks, QObject* parent) : QObject(parent), callbacks_(std::move(callbacks)) {
  new MprisRootAdaptor(this);
  auto* player = new MprisPlayerAdaptor(this);
  player_adaptor_ = player;
  auto bus = QDBusConnection::sessionBus();
  if (!bus.isConnected()) {
    qWarning("BeatHive could not connect to the session D-Bus; MPRIS controls are unavailable.");
    return;
  }
  service_name_ = QStringLiteral("org.mpris.MediaPlayer2.beathive");
  if (!bus.registerService(service_name_)) {
    service_name_ += QStringLiteral(".instance_%1").arg(QCoreApplication::applicationPid());
    if (!bus.registerService(service_name_)) {
      qWarning("BeatHive could not register its MPRIS D-Bus service: %s", qPrintable(bus.lastError().message()));
      service_name_.clear();
      return;
    }
  }
  if (!bus.registerObject(QStringLiteral("/org/mpris/MediaPlayer2"), this, QDBusConnection::ExportAdaptors)) {
    qWarning("BeatHive could not export its MPRIS D-Bus object: %s", qPrintable(bus.lastError().message()));
    bus.unregisterService(service_name_);
    service_name_.clear();
  }
}

MprisBridge::~MprisBridge() {
  if (!service_name_.isEmpty()) {
    auto bus = QDBusConnection::sessionBus();
    bus.unregisterObject(QStringLiteral("/org/mpris/MediaPlayer2"));
    bus.unregisterService(service_name_);
  }
}

void MprisBridge::emit_properties_changed(const QString& interface, const QVariantMap& changed) {
  if (service_name_.isEmpty() || changed.isEmpty()) return;
  auto msg = QDBusMessage::createSignal(QStringLiteral("/org/mpris/MediaPlayer2"),
                                       QStringLiteral("org.freedesktop.DBus.Properties"),
                                       QStringLiteral("PropertiesChanged"));
  msg << interface << changed << QStringList{};
  QDBusConnection::sessionBus().send(msg);
}

void MprisBridge::update(const Track* track, playback::PlayState state, std::chrono::milliseconds position,
                         std::chrono::milliseconds duration, double volume, bool shuffle, RepeatMode repeat,
                         const QString& art_url) {
  QVariantMap changed;
  const QString status = state == playback::PlayState::Playing ? QStringLiteral("Playing")
                       : state == playback::PlayState::Paused ? QStringLiteral("Paused")
                                                              : QStringLiteral("Stopped");
  if (status != playback_status_) { playback_status_ = status; changed.insert("PlaybackStatus", status); }

  QVariantMap metadata;
  if (track) {
    metadata.insert("mpris:trackid", QVariant::fromValue(QDBusObjectPath(
        QStringLiteral("/org/mpris/MediaPlayer2/track/%1").arg(track->id.value))));
    metadata.insert("mpris:length", QVariant::fromValue<qlonglong>(duration.count() * 1000));
    if (!track->tags.title.empty()) metadata.insert("xesam:title", QString::fromUtf8(track->tags.title));
    QStringList artists;
    for (const auto& artist : track->tags.artists) artists.push_back(QString::fromUtf8(artist));
    if (artists.isEmpty()) for (const auto& artist : track->tags.album_artists) artists.push_back(QString::fromUtf8(artist));
    if (!artists.isEmpty()) metadata.insert("xesam:artist", artists);
    if (!track->tags.album.empty()) metadata.insert("xesam:album", QString::fromUtf8(track->tags.album));
    if (!track->tags.album_artists.empty()) {
      QStringList album_artists;
      for (const auto& artist : track->tags.album_artists) album_artists.push_back(QString::fromUtf8(artist));
      metadata.insert("xesam:albumArtist", album_artists);
    }
    if (track->tags.track_no) metadata.insert("xesam:trackNumber", *track->tags.track_no);
    if (!art_url.isEmpty()) metadata.insert("mpris:artUrl", art_url);
    metadata.insert("xesam:url", QUrl::fromLocalFile(QString::fromStdString(to_utf8(track->file.path))).toString());
  } else {
    metadata.insert("mpris:trackid", QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/mpris/MediaPlayer2/TrackList/NoTrack"))));
  }
  if (metadata != metadata_) { metadata_ = metadata; changed.insert("Metadata", metadata_); }
  duration_ = duration;
  position_us_ = std::chrono::duration_cast<std::chrono::microseconds>(position).count();

  const QString loop = repeat == RepeatMode::One ? QStringLiteral("Track")
                      : repeat == RepeatMode::All ? QStringLiteral("Playlist")
                                                  : QStringLiteral("None");
  if (loop != loop_status_) { loop_status_ = loop; changed.insert("LoopStatus", loop); }
  if (shuffle != shuffle_) { shuffle_ = shuffle; changed.insert("Shuffle", shuffle); }
  if (volume != volume_) { volume_ = volume; changed.insert("Volume", volume); }
  emit_properties_changed(QStringLiteral("org.mpris.MediaPlayer2.Player"), changed);
}

void MprisBridge::notify_seeked(std::chrono::milliseconds position) {
  if (auto* player = qobject_cast<MprisPlayerAdaptor*>(player_adaptor_))
    emit player->Seeked(std::chrono::duration_cast<std::chrono::microseconds>(position).count());
}

}  // namespace bh::ui

#include "mpris_bridge.moc"

#endif  // BH_HAS_MPRIS
