#pragma once
#include <QDialog>
#include <QTimer>
#include <QWidget>
#include <array>
#include <functional>
#include <span>

#include "core/model/settings.hpp"
#include "ui/spectrum.hpp"

class QCheckBox;
class QComboBox;
class QLabel;
class QSlider;

namespace bh::ui {

// The equalizer as a picture: the live spectrum of what is playing, with the EQ's frequency
// response drawn over it. Each band is a handle on the curve; drag it up or down (or use the
// wheel), double-click to flatten it.
class EqGraph : public QWidget {
  Q_OBJECT
 public:
  using AudioTap = std::function<int(std::span<float>)>;  // newest samples; returns the sample rate
  explicit EqGraph(AudioTap tap, QWidget* parent = nullptr);

  void set_settings(const EqualizerSettings& s);  // no signal
  QSize sizeHint() const override { return {720, 320}; }
  QSize minimumSizeHint() const override { return {480, 240}; }

 signals:
  void bandChanged(int band, float gain_db);

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void leaveEvent(QEvent*) override;
  void showEvent(QShowEvent*) override;
  void hideEvent(QHideEvent*) override;

 private:
  QRectF plot() const;
  double x_of(double hz) const;
  double y_of(double db) const;
  double db_at(double y) const;
  QPointF handle(int band) const;
  int handle_at(const QPointF& pos) const;
  double response_db(double hz) const;  // the whole chain, pre-amp included
  void set_band(int band, float db);

  AudioTap tap_;
  SpectrumAnalyzer analyzer_;
  std::vector<float> samples_;
  int sample_rate_ = 0;
  QTimer frame_;
  EqualizerSettings eq_;
  int drag_ = -1, hover_ = -1;
};

// The equalizer window. Changes apply as they are made (changed() fires on every edit).
class EqualizerDialog : public QDialog {
  Q_OBJECT
 public:
  EqualizerDialog(const EqualizerSettings& current, EqGraph::AudioTap tap, QWidget* parent = nullptr);
  const EqualizerSettings& value() const { return value_; }

 signals:
  void changed(const EqualizerSettings& value);

 private:
  void load(const EqualizerSettings& s);  // controls from `s`, without emitting
  void emit_changed();
  EqualizerSettings value_;
  EqGraph* graph_;
  QCheckBox* enabled_;
  QComboBox* presets_;
  QSlider* preamp_;
  QLabel* preamp_label_;
  bool loading_ = false;
};

}  // namespace bh::ui
