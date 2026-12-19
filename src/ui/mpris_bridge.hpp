#pragma once

#ifdef BH_HAS_MPRIS

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <chrono>
#include <functional>
#include <memory>

#include "core/model/queue.hpp"
#include "core/model/track.hpp"
#include "core/playback/engine.hpp"

namespace bh::ui {

struct MprisCallbacks {
  std::function<void()> play, pause, play_pause, stop, next, previous, raise;
  std::function<void(std::chrono::milliseconds)> seek;
  std::function<void(double)> set_volume;
  std::function<void(bool)> set_shuffle;
  std::function<void(RepeatMode)> set_repeat;
};

class MprisBridge : public QObject {
  Q_OBJECT
 public:
  explicit MprisBridge(MprisCallbacks callbacks, QObject* parent = nullptr);
  ~MprisBridge() override;

  void update(const Track* track, playback::PlayState state, std::chrono::milliseconds position,
              std::chrono::milliseconds duration, double volume, bool shuffle, RepeatMode repeat,
              const QString& art_url = {});
  void notify_seeked(std::chrono::milliseconds position);

 private:
  friend class MprisRootAdaptor;
  friend class MprisPlayerAdaptor;
  void emit_properties_changed(const QString& interface, const QVariantMap& changed);
  MprisCallbacks callbacks_;
  QString service_name_;
  QString playback_status_ = "Stopped";
  QString loop_status_ = "None";
  QVariantMap metadata_;
  qlonglong position_us_ = 0;
  double volume_ = 1.0;
  bool shuffle_ = false;
  std::chrono::milliseconds duration_{0};
  QObject* player_adaptor_ = nullptr;
};

}  // namespace bh::ui

#endif  // BH_HAS_MPRIS
