#include "ui/equalizer_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

#include <cmath>

#include "core/playback/dsp.hpp"

namespace bh::ui {

namespace {
// Sliders work in tenths of a dB.
constexpr int kScale = 10;
constexpr int kRange = 12 * kScale;

QString db_text(float db) {
  return (db > 0.05f ? QStringLiteral("+") : QString()) + QString::number(static_cast<double>(db), 'f', 1);
}

QString band_name(float hz) {
  return hz >= 1000 ? QStringLiteral("%1k").arg(static_cast<double>(hz) / 1000) : QString::number(std::round(hz));
}

QSlider* make_slider(QWidget* parent) {
  auto* s = new QSlider(Qt::Vertical, parent);
  s->setRange(-kRange, kRange);
  s->setSingleStep(5);
  s->setPageStep(30);
  s->setTickPosition(QSlider::TicksBothSides);
  s->setTickInterval(6 * kScale);
  s->setMinimumHeight(180);
  return s;
}
}  // namespace

EqualizerDialog::EqualizerDialog(const EqualizerSettings& current, QWidget* parent) : QDialog(parent), value_(current) {
  setObjectName("equalizer_dialog");
  setWindowTitle(tr("Equalizer"));
  auto* layout = new QVBoxLayout(this);

  auto* top = new QHBoxLayout;
  enabled_ = new QCheckBox(tr("Enable equalizer"), this);
  presets_ = new QComboBox(this);
  for (const auto& p : playback::kEqPresets) presets_->addItem(tr(p.name), QString::fromLatin1(p.name));
  presets_->addItem(tr("Custom"), QStringLiteral("Custom"));
  auto* reset = new QPushButton(tr("Reset"), this);
  top->addWidget(enabled_);
  top->addStretch(1);
  top->addWidget(new QLabel(tr("Preset"), this));
  top->addWidget(presets_);
  top->addWidget(reset);
  layout->addLayout(top);

  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(10);
  preamp_ = make_slider(this);
  preamp_label_ = new QLabel(this);
  grid->addWidget(preamp_label_, 0, 0, Qt::AlignHCenter);
  grid->addWidget(preamp_, 1, 0, Qt::AlignHCenter);
  grid->addWidget(new QLabel(tr("Pre-amp"), this), 2, 0, Qt::AlignHCenter);
  grid->setColumnMinimumWidth(1, 12);
  for (std::size_t b = 0; b < bands_.size(); ++b) {
    const int col = static_cast<int>(b) + 2;
    bands_[b] = make_slider(this);
    band_labels_[b] = new QLabel(this);
    grid->addWidget(band_labels_[b], 0, col, Qt::AlignHCenter);
    grid->addWidget(bands_[b], 1, col, Qt::AlignHCenter);
    grid->addWidget(new QLabel(band_name(playback::Equalizer::kFrequencies[b]), this), 2, col, Qt::AlignHCenter);
    connect(bands_[b], &QSlider::valueChanged, this, [this] {
      if (loading_) return;
      const QSignalBlocker block(presets_);
      presets_->setCurrentIndex(presets_->findData(QStringLiteral("Custom")));
      edited();
    });
  }
  layout->addLayout(grid);
  auto* hint = new QLabel(tr("dB, from −12 to +12. Lower the pre-amp if boosting causes distortion."), this);
  hint->setEnabled(false);
  layout->addWidget(hint);

  connect(enabled_, &QCheckBox::toggled, this, [this] { edited(); });
  connect(preamp_, &QSlider::valueChanged, this, [this] { edited(); });
  connect(presets_, &QComboBox::currentIndexChanged, this, [this](int i) {
    if (loading_) return;
    const QString name = presets_->itemData(i).toString();
    for (const auto& p : playback::kEqPresets)
      if (name == QLatin1String(p.name)) {
        EqualizerSettings s = value_;
        s.gains_db = p.gains;
        s.preset = p.name;
        s.enabled = true;
        load(s);
        edited();
      }
  });
  connect(reset, &QPushButton::clicked, this, [this] {
    EqualizerSettings s;
    s.enabled = value_.enabled;
    load(s);
    edited();
  });
  load(current);
}

void EqualizerDialog::load(const EqualizerSettings& s) {
  loading_ = true;
  enabled_->setChecked(s.enabled);
  int preset = presets_->findData(QString::fromStdString(s.preset));
  presets_->setCurrentIndex(preset >= 0 ? preset : presets_->findData(QStringLiteral("Custom")));
  preamp_->setValue(static_cast<int>(std::lround(s.preamp_db * kScale)));
  preamp_label_->setText(db_text(s.preamp_db));
  for (std::size_t b = 0; b < bands_.size(); ++b) {
    bands_[b]->setValue(static_cast<int>(std::lround(s.gains_db[b] * kScale)));
    band_labels_[b]->setText(db_text(s.gains_db[b]));
  }
  loading_ = false;
}

void EqualizerDialog::edited() {
  if (loading_) return;
  value_.enabled = enabled_->isChecked();
  value_.preset = presets_->currentData().toString().toStdString();
  value_.preamp_db = static_cast<float>(preamp_->value()) / kScale;
  preamp_label_->setText(db_text(value_.preamp_db));
  for (std::size_t b = 0; b < bands_.size(); ++b) {
    value_.gains_db[b] = static_cast<float>(bands_[b]->value()) / kScale;
    band_labels_[b]->setText(db_text(value_.gains_db[b]));
  }
  emit changed(value_);
}

}  // namespace bh::ui
