#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QNetworkAccessManager>
#include <QPixmap>
#include <QPointer>
#include <QWidget>
#include <chrono>
#include <functional>
#include <span>
#include <vector>

#include "core/model/track.hpp"
#include "core/playback/engine.hpp"
#include "ui/cover_cache.hpp"
#include "ui/spectrum.hpp"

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

// A soft, gaussian-like blur (three box passes) of an opaque image; edges are clamped.
QImage blur_image(const QImage& image, int radius);

// Supplies the newest mono samples and returns their sample rate (0 = none), like Engine::recent_samples.
using AudioTap = std::function<int(std::span<float>)>;

// A full-window lyrics canvas: blurred cover art, timed lyrics and a live spectrum.
class NowPlayingStage : public QWidget {
  Q_OBJECT
 public:
  explicit NowPlayingStage(CoverCache& covers, QWidget* parent = nullptr);
  void set_track(const Track* track);
  void set_position(std::chrono::milliseconds position, playback::PlayState state);
  void set_fullscreen(bool fullscreen);
  void set_audio_tap(AudioTap tap) { tap_ = std::move(tap); }

 signals:
  void fullscreenRequested(bool fullscreen);
  void seekRequested(std::chrono::milliseconds position);  // a lyric line was clicked

 protected:
  void paintEvent(QPaintEvent*) override;
  void showEvent(QShowEvent*) override;
  void hideEvent(QHideEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent*) override;

 private:
  void advance();
  std::chrono::milliseconds playhead() const;
  QRect lyrics_area() const;
  QRect spectrum_area() const;
  void layout_lyrics();
  double lyric_target() const;
  int line_at(QPoint pos) const;  // the lyric line drawn under `pos`, or -1
  void paint_background(QPainter& p);
  void paint_lyrics(QPainter& p, const QRect& area);
  void paint_spectrum(QPainter& p, const QRect& area);
  void load_local_lyrics();
  void find_online_lyrics();
  void set_lyrics(std::vector<LyricLine> lines, const QString& message);
  int current_line() const;

  CoverCache& covers_;
  QNetworkAccessManager network_;
  QPointer<QNetworkReply> reply_;
  QPushButton *online_button_, *fullscreen_button_;
  QLabel *cover_, *title_, *artist_, *status_;
  QTimer* animation_;
  QString track_title_, track_artist_, track_album_;
  std::filesystem::path current_path_;
  std::chrono::milliseconds duration_{0};
  QString lyric_status_;
  QImage blurred_cover_;  // small; scaled to the canvas into background_
  QPixmap background_;
  QColor tint_;  // a vivid colour taken from the cover, for the spectrum and glow
  std::vector<LyricLine> lines_;
  std::vector<int> line_tops_, line_heights_;
  QSize lyric_layout_size_;
  double scroll_ = 0;  // eased lyric position, in layout pixels
  bool snap_scroll_ = true;
  int hovered_line_ = -1;
  AudioTap tap_;
  SpectrumAnalyzer spectrum_;
  std::vector<float> samples_;
  QElapsedTimer frame_clock_, position_clock_;
  double time_ = 0;
  TrackId track_id_;
  std::chrono::milliseconds position_{0};
  playback::PlayState state_ = playback::PlayState::Stopped;
  std::uint64_t request_generation_ = 0;
  bool fullscreen_ = false;
};

}  // namespace bh::ui
