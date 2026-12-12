#include "ui/equalizer_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

#include "core/playback/dsp.hpp"
#include "ui/theme.hpp"

namespace bh::ui {

namespace {
constexpr double kMinHz = 20, kMaxHz = 20000;
constexpr double kRangeDb = 15;    // the plot spans -15..+15 dB
constexpr double kMaxGain = 12;    // what a band can be set to
constexpr int kSpectrumBands = 96;
constexpr double kHandleR = 7;

QString db_text(double db) {
  if (std::abs(db) < 0.05) return QStringLiteral("0 dB");
  return QStringLiteral("%1%2 dB").arg(db > 0 ? "+" : "−").arg(std::abs(db), 0, 'f', 1);
}

QString hz_text(double hz) {
  return hz >= 1000 ? QStringLiteral("%1k").arg(hz / 1000, 0, 'g', 3) : QString::number(std::round(hz));
}

float snap(float db) { return std::clamp(std::round(db * 2) / 2, static_cast<float>(-kMaxGain), static_cast<float>(kMaxGain)); }
}  // namespace

// ------------------------------------------------------------------ EqGraph

EqGraph::EqGraph(AudioTap tap, QWidget* parent) : QWidget(parent), tap_(std::move(tap)) {
  setObjectName("eq_graph");
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  samples_.resize(SpectrumAnalyzer::kFftSize);
  frame_.setInterval(33);
  connect(&frame_, &QTimer::timeout, this, [this] {
    static QElapsedTimer clock;
    const float dt = clock.isValid() ? static_cast<float>(clock.restart()) / 1000.0f : 0.033f;
    if (!clock.isValid()) clock.start();
    sample_rate_ = tap_ ? tap_(samples_) : 0;
    analyzer_.update(sample_rate_ > 0 ? std::span<const float>(samples_) : std::span<const float>(), sample_rate_,
                     kSpectrumBands, std::clamp(dt, 0.0f, 0.2f));
    update();
  });
}

void EqGraph::showEvent(QShowEvent*) { frame_.start(); }
void EqGraph::hideEvent(QHideEvent*) { frame_.stop(); }

void EqGraph::set_settings(const EqualizerSettings& s) {
  eq_ = s;
  update();
}

QRectF EqGraph::plot() const { return QRectF(rect()).adjusted(44, 16, -16, -30); }

double EqGraph::x_of(double hz) const {
  const QRectF r = plot();
  return r.left() + r.width() * std::log(hz / kMinHz) / std::log(kMaxHz / kMinHz);
}

double EqGraph::y_of(double db) const {
  const QRectF r = plot();
  return r.center().y() - db / kRangeDb * r.height() / 2;
}

double EqGraph::db_at(double y) const {
  const QRectF r = plot();
  return (r.center().y() - y) / (r.height() / 2) * kRangeDb;
}

QPointF EqGraph::handle(int band) const {
  return {x_of(playback::Equalizer::kFrequencies[static_cast<std::size_t>(band)]),
          y_of(eq_.gains_db[static_cast<std::size_t>(band)])};
}

int EqGraph::handle_at(const QPointF& pos) const {
  int best = -1;
  double best_d = 1e9;
  for (int b = 0; b < static_cast<int>(EqualizerSettings::kBands); ++b) {
    const QPointF h = handle(b);
    // Generous: anywhere in the band's column grabs it, the handle itself most of all.
    const double d = std::abs(h.x() - pos.x()) + 0.25 * std::abs(h.y() - pos.y());
    if (d < best_d) {
      best_d = d;
      best = b;
    }
  }
  return best_d < 28 ? best : -1;
}

double EqGraph::response_db(double hz) const {
  constexpr int kRate = 48000;
  playback::Equalizer eq;
  eq.configure(eq_.gains_db, eq_.preamp_db, kRate);
  const double w = 2 * std::numbers::pi * hz / kRate;
  const std::complex<double> z1 = std::polar(1.0, -w), z2 = std::polar(1.0, -2 * w);
  double db = eq_.preamp_db;
  for (std::size_t b = 0; b < EqualizerSettings::kBands; ++b) {
    if (!eq.band_active(b)) continue;
    const auto& k = eq.coeffs(b);
    const auto h = (static_cast<double>(k.b0) + static_cast<double>(k.b1) * z1 + static_cast<double>(k.b2) * z2) /
                   (1.0 + static_cast<double>(k.a1) * z1 + static_cast<double>(k.a2) * z2);
    db += 20 * std::log10(std::max(std::abs(h), 1e-6));
  }
  return db;
}

void EqGraph::paintEvent(QPaintEvent*) {
  const Theme& t = theme();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const QRectF r = plot();

  // Panel.
  QLinearGradient bg(r.topLeft(), r.bottomLeft());
  bg.setColorAt(0, t.base);
  bg.setColorAt(1, t.panel);
  p.setPen(Qt::NoPen);
  p.setBrush(bg);
  p.drawRoundedRect(r.adjusted(-6, -6, 6, 6), 10, 10);

  // Live spectrum: soft bars rising from the bottom.
  const auto& levels = analyzer_.levels();
  if (!levels.empty()) {
    const double lo = 35, hi = std::min(16000.0, sample_rate_ > 0 ? sample_rate_ * 0.5 : 16000.0);
    QColor fill = t.accent;
    QPainterPath area;
    area.moveTo(x_of(lo), r.bottom());
    for (std::size_t i = 0; i < levels.size(); ++i) {
      const double hz = lo * std::pow(hi / lo, (static_cast<double>(i) + 0.5) / static_cast<double>(levels.size()));
      area.lineTo(x_of(hz), r.bottom() - std::clamp<double>(levels[i], 0, 1) * r.height() * 0.92);
    }
    area.lineTo(x_of(hi), r.bottom());
    area.closeSubpath();
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    fill.setAlphaF(0.34f);
    g.setColorAt(0, fill);
    fill.setAlphaF(0.05f);
    g.setColorAt(1, fill);
    p.setBrush(g);
    p.setPen(Qt::NoPen);
    p.save();
    p.setClipRect(r);
    p.drawPath(area);
    p.restore();
  }

  // Grid.
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.82);
  p.setFont(small);
  for (double db : {-12.0, -6.0, 0.0, 6.0, 12.0}) {
    QColor line = t.border;
    if (db == 0) line = t.faint;
    p.setPen(QPen(line, db == 0 ? 1.2 : 1, db == 0 ? Qt::SolidLine : Qt::DotLine));
    p.drawLine(QPointF(r.left(), y_of(db)), QPointF(r.right(), y_of(db)));
    p.setPen(t.faint);
    p.drawText(QRectF(0, y_of(db) - 8, r.left() - 10, 16), Qt::AlignRight | Qt::AlignVCenter,
               db == 0 ? QStringLiteral("0") : QStringLiteral("%1%2").arg(db > 0 ? "+" : "−").arg(std::abs(db)));
  }
  for (std::size_t b = 0; b < EqualizerSettings::kBands; ++b) {
    const double x = x_of(playback::Equalizer::kFrequencies[b]);
    p.setPen(QPen(t.border, 1, Qt::DotLine));
    p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
    p.setPen(static_cast<int>(b) == hover_ || static_cast<int>(b) == drag_ ? t.text : t.faint);
    p.drawText(QRectF(x - 24, r.bottom() + 8, 48, 16), Qt::AlignCenter, hz_text(playback::Equalizer::kFrequencies[b]));
  }

  // Response curve.
  const QColor ink = eq_.enabled ? t.accent : t.faint;
  QPainterPath curve;
  constexpr int kSteps = 220;
  for (int i = 0; i <= kSteps; ++i) {
    const double hz = kMinHz * std::pow(kMaxHz / kMinHz, static_cast<double>(i) / kSteps);
    const QPointF pt(x_of(hz), y_of(std::clamp(response_db(hz), -kRangeDb, kRangeDb)));
    if (i == 0) curve.moveTo(pt);
    else curve.lineTo(pt);
  }
  QPainterPath under = curve;
  under.lineTo(r.right(), y_of(0));
  under.lineTo(r.left(), y_of(0));
  under.closeSubpath();
  QColor wash = ink;
  wash.setAlphaF(eq_.enabled ? 0.16f : 0.08f);
  p.setPen(Qt::NoPen);
  p.setBrush(wash);
  p.drawPath(under);
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen(ink, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.drawPath(curve);

  // Handles.
  for (int b = 0; b < static_cast<int>(EqualizerSettings::kBands); ++b) {
    const QPointF h = handle(b);
    const bool hot = b == hover_ || b == drag_;
    if (hot) {
      QColor halo = ink;
      halo.setAlphaF(0.25f);
      p.setPen(Qt::NoPen);
      p.setBrush(halo);
      p.drawEllipse(h, kHandleR + 6, kHandleR + 6);
    }
    p.setPen(QPen(ink, 2));
    p.setBrush(hot ? ink : t.base);
    p.drawEllipse(h, kHandleR, kHandleR);
  }

  // The value being edited.
  const int shown = drag_ >= 0 ? drag_ : hover_;
  if (shown >= 0) {
    const QPointF h = handle(shown);
    const QString label = db_text(eq_.gains_db[static_cast<std::size_t>(shown)]);
    QFont f = font();
    f.setBold(true);
    p.setFont(f);
    const QFontMetrics fm(f);
    QRectF bubble(0, 0, fm.horizontalAdvance(label) + 16, fm.height() + 8);
    bubble.moveCenter(QPointF(h.x(), h.y() - kHandleR - 8 - bubble.height() / 2));
    if (bubble.top() < r.top()) bubble.moveTop(h.y() + kHandleR + 8);
    bubble.moveLeft(std::clamp(bubble.left(), r.left(), r.right() - bubble.width()));
    p.setPen(Qt::NoPen);
    p.setBrush(t.raised);
    p.drawRoundedRect(bubble, 6, 6);
    p.setPen(t.text);
    p.drawText(bubble, Qt::AlignCenter, label);
  }
}

void EqGraph::set_band(int band, float db) {
  db = snap(db);
  auto& g = eq_.gains_db[static_cast<std::size_t>(band)];
  if (g == db) return;
  g = db;
  update();
  emit bandChanged(band, db);
}

void EqGraph::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return;
  drag_ = handle_at(e->position());
  if (drag_ >= 0) set_band(drag_, static_cast<float>(db_at(e->position().y())));
}

void EqGraph::mouseMoveEvent(QMouseEvent* e) {
  if (drag_ >= 0) {
    set_band(drag_, static_cast<float>(db_at(e->position().y())));
    return;
  }
  const int h = handle_at(e->position());
  if (h != hover_) {
    hover_ = h;
    setCursor(h >= 0 ? Qt::SizeVerCursor : Qt::ArrowCursor);
    update();
  }
}

void EqGraph::mouseReleaseEvent(QMouseEvent*) {
  drag_ = -1;
  update();
}

void EqGraph::mouseDoubleClickEvent(QMouseEvent* e) {
  if (const int b = handle_at(e->position()); b >= 0) set_band(b, 0);
}

void EqGraph::wheelEvent(QWheelEvent* e) {
  const int b = handle_at(e->position());
  if (b < 0) return QWidget::wheelEvent(e);
  set_band(b, eq_.gains_db[static_cast<std::size_t>(b)] + (e->angleDelta().y() > 0 ? 0.5f : -0.5f));
  e->accept();
}

void EqGraph::leaveEvent(QEvent*) {
  hover_ = -1;
  update();
}

// ------------------------------------------------------------ EqualizerDialog

EqualizerDialog::EqualizerDialog(const EqualizerSettings& current, EqGraph::AudioTap tap, QWidget* parent)
    : QDialog(parent), value_(current) {
  setObjectName("equalizer_dialog");
  setWindowTitle(tr("Equalizer"));
  resize(780, 470);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(20, 16, 20, 16);
  layout->setSpacing(12);

  auto* title = new QLabel(tr("Equalizer"), this);
  title->setObjectName("genre_title");
  enabled_ = new QCheckBox(tr("On"), this);
  presets_ = new QComboBox(this);
  for (const auto& p : playback::kEqPresets) presets_->addItem(tr(p.name), QString::fromLatin1(p.name));
  presets_->addItem(tr("Custom"), QStringLiteral("Custom"));
  presets_->setMinimumWidth(150);
  auto* reset = new QPushButton(tr("Reset"), this);
  auto* top = new QHBoxLayout;
  top->setSpacing(12);
  top->addWidget(title);
  top->addSpacing(8);
  top->addWidget(enabled_);
  top->addStretch(1);
  top->addWidget(presets_);
  top->addWidget(reset);
  layout->addLayout(top);

  graph_ = new EqGraph(std::move(tap), this);
  layout->addWidget(graph_, 1);

  preamp_ = new QSlider(Qt::Horizontal, this);
  preamp_->setRange(-120, 120);  // tenths of a dB
  preamp_->setSingleStep(5);
  preamp_->setPageStep(30);
  preamp_label_ = new QLabel(this);
  preamp_label_->setMinimumWidth(64);
  auto* hint = new QLabel(tr("Drag the points, or scroll over them. Double-click a point to flatten it."), this);
  hint->setObjectName("np_album");
  auto* bottom = new QHBoxLayout;
  bottom->setSpacing(10);
  bottom->addWidget(new QLabel(tr("Pre-amp"), this));
  bottom->addWidget(preamp_, 1);
  bottom->addWidget(preamp_label_);
  bottom->addSpacing(16);
  bottom->addWidget(hint, 2);
  layout->addLayout(bottom);

  connect(graph_, &EqGraph::bandChanged, this, [this](int band, float db) {
    value_.gains_db[static_cast<std::size_t>(band)] = db;
    value_.enabled = true;  // shaping the curve means you want to hear it
    {
      const QSignalBlocker block(enabled_);
      enabled_->setChecked(true);
    }
    {
      const QSignalBlocker block(presets_);
      presets_->setCurrentIndex(presets_->findData(QStringLiteral("Custom")));
    }
    value_.preset = "Custom";
    emit_changed();
  });
  connect(enabled_, &QCheckBox::toggled, this, [this](bool on) {
    if (loading_) return;
    value_.enabled = on;
    emit_changed();
  });
  connect(preamp_, &QSlider::valueChanged, this, [this](int v) {
    if (loading_) return;
    value_.preamp_db = static_cast<float>(v) / 10;
    emit_changed();
  });
  connect(presets_, &QComboBox::currentIndexChanged, this, [this](int i) {
    if (loading_) return;
    const QString name = presets_->itemData(i).toString();
    for (const auto& p : playback::kEqPresets)
      if (name == QLatin1String(p.name)) {
        value_.gains_db = p.gains;
        value_.preset = p.name;
        value_.enabled = true;
        load(value_);
        emit_changed();
      }
  });
  connect(reset, &QPushButton::clicked, this, [this] {
    const bool on = value_.enabled;
    value_ = EqualizerSettings{};
    value_.enabled = on;
    load(value_);
    emit_changed();
  });
  load(current);
}

void EqualizerDialog::load(const EqualizerSettings& s) {
  loading_ = true;
  enabled_->setChecked(s.enabled);
  const int preset = presets_->findData(QString::fromStdString(s.preset));
  presets_->setCurrentIndex(preset >= 0 ? preset : presets_->findData(QStringLiteral("Custom")));
  preamp_->setValue(static_cast<int>(std::lround(s.preamp_db * 10)));
  preamp_label_->setText(db_text(s.preamp_db));
  graph_->set_settings(s);
  loading_ = false;
}

void EqualizerDialog::emit_changed() {
  preamp_label_->setText(db_text(value_.preamp_db));
  graph_->set_settings(value_);
  emit changed(value_);
}

}  // namespace bh::ui
