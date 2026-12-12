#pragma once
#include <QDialog>
#include <array>

#include "core/model/settings.hpp"

class QCheckBox;
class QComboBox;
class QLabel;
class QSlider;

namespace bh::ui {

// The 10-band equalizer. Changes apply as they are made (changed() fires on every edit).
class EqualizerDialog : public QDialog {
  Q_OBJECT
 public:
  explicit EqualizerDialog(const EqualizerSettings& current, QWidget* parent = nullptr);
  const EqualizerSettings& value() const { return value_; }

 signals:
  void changed(const EqualizerSettings& value);

 private:
  void load(const EqualizerSettings& s);  // sliders and labels from `s`, without emitting
  void edited();                           // a control moved: read them back and emit
  EqualizerSettings value_;
  QCheckBox* enabled_;
  QComboBox* presets_;
  QSlider* preamp_;
  QLabel* preamp_label_;
  std::array<QSlider*, EqualizerSettings::kBands> bands_{};
  std::array<QLabel*, EqualizerSettings::kBands> band_labels_{};
  bool loading_ = false;
};

}  // namespace bh::ui
