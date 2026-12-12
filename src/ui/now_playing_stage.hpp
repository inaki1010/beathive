#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QPixmap>
#include <QWidget>
#include <chrono>
#include <functional>
#include <span>
#include <vector>

#include "core/model/track.hpp"
#include "core/playback/engine.hpp"
#include "ui/cover_cache.hpp"
#include "ui/spectrum.hpp"

class QBoxLayout;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QTimer;

namespace bh::ui {

class IconButton;
class LyricsService;
class SeekSlider;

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
// Two layouts: Lyrics (lyrics centre stage) and Album (a large cover, title and artist beside
// the lyrics). In fullscreen it can also show its own playback controls.
class NowPlayingStage : public QWidget {
  Q_OBJECT
 public:
  // Lyrics: lyrics alone. Album: cover beside the lyrics. Cover: cover, title and artist centred, no lyrics.
  enum class Layout { Lyrics, Album, Cover };

  NowPlayingStage(CoverCache& covers, LyricsService& lyrics, QWidget* parent = nullptr);
  void set_track(const Track* track);
  void set_position(std::chrono::milliseconds position, playback::PlayState state);
  void set_fullscreen(bool fullscreen);
  void set_audio_tap(AudioTap tap) { tap_ = std::move(tap); }
  void reload_lyrics();  // the lyrics file may have been added or removed

  void set_layout(Layout layout);
  Layout layout() const { return layout_; }
  void set_controls_enabled(bool on);  // only shown while fullscreen
  bool controls_enabled() const { return controls_enabled_; }

 signals:
  void fullscreenRequested(bool fullscreen);
  void seekRequested(std::chrono::milliseconds position);  // a lyric line or the seek bar
  void previousRequested();
  void playPauseRequested();
  void nextRequested();

 protected:
  void paintEvent(QPaintEvent*) override;
  void showEvent(QShowEvent*) override;
  void hideEvent(QHideEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent*) override;
  void keyPressEvent(QKeyEvent* event) override;

 private:
  void advance();
  std::chrono::milliseconds playhead() const;
  int header_bottom() const;
  QRect content_area() const;  // between the header and the controls/spectrum
  QRect album_column() const;  // Album layout: the cover, titles and controls
  struct AlbumGeometry {
    QRect cover;
    int title_px = 0, artist_px = 0;
    int text_top = 0;
    int column_width = 0;
    QRect controls;  // empty when the controls are hidden
  };
  AlbumGeometry album_geometry() const;
  QRect lyrics_area() const;
  QRect spectrum_area() const;
  void place_controls();
  void update_chrome();  // which header buttons and labels show
  void layout_lyrics();
  int lyric_pixel_size() const;
  double lyric_target() const;
  int line_at(QPoint pos) const;  // the lyric line drawn under `pos`, or -1
  void paint_background(QPainter& p);
  void paint_album(QPainter& p, const QRect& column);
  void paint_lyrics(QPainter& p, const QRect& area);
  void paint_spectrum(QPainter& p, const QRect& area);
  void find_online_lyrics();
  void set_lyrics(std::vector<LyricLine> lines, const QString& message);
  int current_line() const;

  CoverCache& covers_;
  LyricsService& lyrics_service_;
  QPushButton *online_button_, *lyrics_button_, *layout_button_, *controls_button_, *fullscreen_button_;
  QLabel *cover_, *title_, *artist_;
  QWidget* controls_;
  QBoxLayout* controls_layout_;
  QHBoxLayout* buttons_layout_;
  IconButton *prev_button_, *play_button_, *next_button_;
  SeekSlider* seek_;
  QLabel *elapsed_, *remaining_;
  bool seek_dragging_ = false;
  QTimer* animation_;
  Track track_;  // a copy of what's playing (empty id when nothing)
  QString track_title_, track_artist_, track_album_;
  QString lyric_status_;
  bool has_lyrics_file_ = false;
  bool searching_ = false;
  QPixmap cover_art_;     // sharp, for the Album layout
  QImage blurred_cover_;  // small; scaled to the canvas into background_
  QPixmap background_;
  QColor tint_;  // the cover's dominant colour, for the spectrum and glow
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
  std::chrono::milliseconds position_{0};
  playback::PlayState state_ = playback::PlayState::Stopped;
  Layout layout_ = Layout::Lyrics;
  bool controls_enabled_ = true;
  bool fullscreen_ = false;
};

}  // namespace bh::ui
