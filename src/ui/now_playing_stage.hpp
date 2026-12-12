#pragma once

#include <QNetworkAccessManager>
#include <QPixmap>
#include <QPointer>
#include <QWidget>
#include <chrono>
#include <vector>

#include "core/model/track.hpp"
#include "core/playback/engine.hpp"
#include "ui/cover_cache.hpp"

class QLabel;
class QPushButton;
class QNetworkReply;
class QTimer;

namespace bh::ui {

struct LyricLine {
  std::chrono::milliseconds time{0};
  QString text;
};

std::vector<LyricLine> parse_lrc(const QString& contents);

// A full-window lyrics canvas: blurred cover art, timed lyrics and an animated spectrum.
class NowPlayingStage : public QWidget {
  Q_OBJECT
 public:
  explicit NowPlayingStage(CoverCache& covers, QWidget* parent = nullptr);
  void set_track(const Track* track);
  void set_position(std::chrono::milliseconds position, playback::PlayState state);
  void set_fullscreen(bool fullscreen);

 signals:
  void fullscreenRequested(bool fullscreen);

 protected:
  void paintEvent(QPaintEvent*) override;

 private:
  void load_local_lyrics();
  void find_online_lyrics();
  void set_lyrics(std::vector<LyricLine> lines, const QString& message);
  int current_line() const;

  CoverCache& covers_;
  QNetworkAccessManager network_;
  QPointer<QNetworkReply> reply_;
  QPushButton *online_button_, *fullscreen_button_;
  QLabel *title_, *artist_, *status_;
  QTimer* animation_;
  QString track_title_, track_artist_, track_album_;
  std::filesystem::path current_path_;
  std::chrono::milliseconds duration_{0};
  QString lyric_status_;
  QPixmap blurred_cover_;
  std::vector<LyricLine> lines_;
  TrackId track_id_;
  std::chrono::milliseconds position_{0};
  playback::PlayState state_ = playback::PlayState::Stopped;
  std::uint64_t request_generation_ = 0;
  std::uint64_t animation_frame_ = 0;
  bool fullscreen_ = false;
};

}  // namespace bh::ui
