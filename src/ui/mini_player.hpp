#pragma once
#include <QWidget>
#include <chrono>

#include "core/playback/engine.hpp"
#include "ui/controls.hpp"
#include "ui/glyphs.hpp"

namespace bh::ui {

// A small window that stands in for the main one: cover, title, controls and a seek bar.
// Drag it anywhere. It asks to stay on top; Wayland compositors may ignore that.
class MiniPlayer : public QWidget {
  Q_OBJECT
 public:
  explicit MiniPlayer(QWidget* parent = nullptr);
  void set_track(const QString& title, const QString& artist, const QPixmap& cover);
  void set_state(playback::PlayState state);
  void set_position(std::chrono::milliseconds at, std::chrono::milliseconds length);
  int cover_side() const { return cover_->width(); }

 signals:
  void previousClicked();
  void playPauseClicked();
  void nextClicked();
  void seekRequested(qint64 ms);
  void expandRequested();

 protected:
  void mousePressEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void keyPressEvent(QKeyEvent*) override;
  void closeEvent(QCloseEvent*) override;

 private:
  CoverView* cover_;
  ElidedLabel *title_, *artist_;
  IconButton *prev_, *play_, *next_;
  SeekSlider* seek_;
};

}  // namespace bh::ui
