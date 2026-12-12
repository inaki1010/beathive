#include "ui/now_playing_stage.hpp"

#include <QFile>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <cmath>

#include "core/util/text.hpp"
#include "ui/controls.hpp"
#include "ui/glyphs.hpp"
#include "ui/lyrics_service.hpp"
#include "ui/qt_util.hpp"
#include "ui/theme.hpp"

namespace bh::ui {

std::vector<LyricLine> parse_lrc(const QString& contents) {
  static const QRegularExpression timestamp(R"(\[(\d+):(\d{2})(?:[.:](\d{1,3}))?\])");
  static const QRegularExpression offset(R"(\[offset:([+-]?\d+)\])", QRegularExpression::CaseInsensitiveOption);
  std::vector<LyricLine> out;
  QString normalized = contents;
  if (!normalized.isEmpty() && normalized.front() == QChar::ByteOrderMark) normalized.remove(0, 1);
  qint64 offset_ms = 0;
  const auto offset_match = offset.match(normalized);
  if (offset_match.hasMatch()) offset_ms = offset_match.captured(1).toLongLong();

  for (const QString& raw : normalized.split(QRegularExpression("\\r?\\n"), Qt::SkipEmptyParts)) {
    auto it = timestamp.globalMatch(raw);
    if (!it.hasNext()) continue;
    QString text = raw;
    std::vector<std::chrono::milliseconds> times;
    while (it.hasNext()) {
      const auto match = it.next();
      const qint64 minutes = match.captured(1).toLongLong();
      const qint64 seconds = match.captured(2).toLongLong();
      QString fraction = match.captured(3);
      while (fraction.size() < 3 && !fraction.isEmpty()) fraction += '0';
      const qint64 millis = fraction.isEmpty() ? 0 : fraction.toLongLong();
      times.emplace_back(std::chrono::milliseconds{std::max<qint64>(0, minutes * 60000 + seconds * 1000 + millis + offset_ms)});
    }
    text.replace(timestamp, QString());
    text = text.trimmed();
    if (text.isEmpty()) continue;
    for (auto time : times) out.push_back({time, text});
  }
  std::stable_sort(out.begin(), out.end(), [](const LyricLine& a, const LyricLine& b) { return a.time < b.time; });
  return out;
}

namespace {

QColor mix(const QColor& a, const QColor& b, double t) {
  return QColor::fromRgbF(static_cast<float>(a.redF() + (b.redF() - a.redF()) * t),
                          static_cast<float>(a.greenF() + (b.greenF() - a.greenF()) * t),
                          static_cast<float>(a.blueF() + (b.blueF() - a.blueF()) * t));
}

double smoothstep(double x) {
  x = std::clamp(x, 0.0, 1.0);
  return x * x * (3 - 2 * x);
}

void box_blur_pass(QImage& image, int radius, bool horizontal) {
  const int w = image.width(), h = image.height();
  const int len = horizontal ? w : h, lines = horizontal ? h : w;
  const int div = 2 * radius + 1;
  std::vector<QRgb> in(static_cast<std::size_t>(len));
  for (int l = 0; l < lines; ++l) {
    auto px = [&](int i) -> QRgb& {
      return horizontal ? reinterpret_cast<QRgb*>(image.scanLine(l))[i] : reinterpret_cast<QRgb*>(image.scanLine(i))[l];
    };
    for (int i = 0; i < len; ++i) in[static_cast<std::size_t>(i)] = px(i);
    auto at = [&](int i) { return in[static_cast<std::size_t>(std::clamp(i, 0, len - 1))]; };
    int r = 0, g = 0, b = 0;
    for (int i = -radius; i <= radius; ++i) {
      const QRgb c = at(i);
      r += qRed(c), g += qGreen(c), b += qBlue(c);
    }
    for (int i = 0; i < len; ++i) {
      px(i) = qRgb(r / div, g / div, b / div);
      const QRgb add = at(i + radius + 1), sub = at(i - radius);
      r += qRed(add) - qRed(sub), g += qGreen(add) - qGreen(sub), b += qBlue(add) - qBlue(sub);
    }
  }
}

// The cover's dominant colour: the hue family covering the most of it (greys count too, so a
// black-and-white cover gets white bars). Only lifted enough to stay visible on the dark backdrop.
QColor cover_tint(const QImage& image) {
  struct Bucket { double weight = 0, r = 0, g = 0, b = 0; };
  std::array<Bucket, 13> buckets{};  // 12 hue families + neutral
  for (int y = 0; y < image.height(); y += 2) {
    const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
    for (int x = 0; x < image.width(); x += 2) {
      const QColor c(row[x]);
      const double s = c.hsvSaturationF(), v = c.valueF();
      if (v < 0.12) continue;  // near-black says nothing about the cover's colour
      const bool neutral = c.hsvHue() < 0 || s < 0.15;
      auto& bucket = buckets[neutral ? 12 : static_cast<std::size_t>(c.hsvHue() / 30)];
      const double weight = neutral ? 0.3 : 0.3 + s;  // colour wins over grey unless the cover is mostly grey
      bucket.weight += weight;
      bucket.r += c.redF() * weight, bucket.g += c.greenF() * weight, bucket.b += c.blueF() * weight;
    }
  }
  const auto best = std::max_element(buckets.begin(), buckets.end(), [](const Bucket& a, const Bucket& b) { return a.weight < b.weight; });
  if (best->weight <= 0) return QColor(235, 235, 240);
  const QColor avg = QColor::fromRgbF(static_cast<float>(best->r / best->weight), static_cast<float>(best->g / best->weight),
                                      static_cast<float>(best->b / best->weight));
  if (best == buckets.end() - 1) return QColor::fromHsvF(avg.hsvHueF(), std::min(0.12f, avg.hsvSaturationF()), std::max(0.85f, avg.valueF()));
  return QColor::fromHsvF(avg.hsvHueF(), std::clamp(avg.hsvSaturationF(), 0.4f, 0.95f), std::max(0.8f, avg.valueF()));
}

// The bundled Manrope (OFL) for lyrics; falls back to the UI font if it can't be loaded.
QFont lyric_font(const QFont& fallback, int pixel_size) {
  static const QString family = [] {
    const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Manrope.ttf"));
    const auto families = id < 0 ? QStringList{} : QFontDatabase::applicationFontFamilies(id);
    return families.isEmpty() ? QString() : families.front();
  }();
  QFont font = fallback;
  if (!family.isEmpty()) {
    font = QFont(family);
    font.setVariableAxis(QFont::Tag("wght"), 800);
  }
  font.setPixelSize(pixel_size);
  font.setWeight(QFont::ExtraBold);
  font.setLetterSpacing(QFont::PercentageSpacing, 98);
  return font;
}

QPixmap rounded_cover(const QPixmap& cover, int size, qreal dpr) {
  QPixmap out(QSize(size, size) * dpr);
  out.setDevicePixelRatio(dpr);
  out.fill(Qt::transparent);
  QPainter p(&out);
  p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
  QPainterPath path;
  path.addRoundedRect(QRectF(0, 0, size, size), 8, 8);
  p.setClipPath(path);
  p.drawPixmap(QRect(0, 0, size, size), cover.scaled(QSize(size, size) * dpr, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
  return out;
}

// Faint film grain, tiled over the backdrop so its smooth gradients don't band.
const QPixmap& grain() {
  static const QPixmap tile = [] {
    QImage img(128, 128, QImage::Format_ARGB32_Premultiplied);
    std::uint32_t seed = 0x9e3779b9u;
    for (int y = 0; y < img.height(); ++y)
      for (int x = 0; x < img.width(); ++x) {
        seed = seed * 1664525u + 1013904223u;
        const int v = static_cast<int>(seed >> 24);
        const int a = 9;
        img.setPixel(x, y, qRgba(v * a / 255, v * a / 255, v * a / 255, a));
      }
    return QPixmap::fromImage(img);
  }();
  return tile;
}

}  // namespace

QImage blur_image(const QImage& image, int radius) {
  QImage out = image.convertToFormat(QImage::Format_RGB32);
  if (radius <= 0 || out.isNull()) return out;
  for (int pass = 0; pass < 3; ++pass) {
    box_blur_pass(out, radius, true);
    box_blur_pass(out, radius, false);
  }
  return out;
}

namespace {
QString time_text(std::chrono::milliseconds ms) { return qs(text::format_duration(ms)); }
}  // namespace

NowPlayingStage::NowPlayingStage(CoverCache& covers, LyricsService& lyrics, QWidget* parent)
    : QWidget(parent), covers_(covers), lyrics_service_(lyrics) {
  setObjectName("now_playing_stage");
  setAttribute(Qt::WA_StyledBackground);
  setAttribute(Qt::WA_OpaquePaintEvent);
  setMinimumSize(520, 360);
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);

  cover_ = new QLabel(this);
  cover_->setObjectName("stage_cover");
  cover_->setFixedSize(64, 64);
  title_ = new QLabel(this);
  title_->setObjectName("stage_title");
  artist_ = new QLabel(this);
  artist_->setObjectName("stage_artist");

  auto button = [this](const QString& text, bool checkable) {
    auto* b = new QPushButton(text, this);
    b->setObjectName("stage_button");
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::NoFocus);
    b->setFixedHeight(32);
    b->setCheckable(checkable);
    return b;
  };
  online_button_ = button(tr("Find lyrics online"), false);
  online_button_->setToolTip(tr("Searches lrclib.net (sends the title, artist, album and length) and saves the lyrics next to the song"));
  lyrics_button_ = button(tr("Lyrics"), true);
  lyrics_button_->setToolTip(tr("Show the lyrics; turn off for just the cover, centred"));
  layout_button_ = button(tr("Album view"), true);
  layout_button_->setToolTip(tr("Show a large cover, title and artist beside the lyrics"));
  controls_button_ = button(tr("Controls"), true);
  controls_button_->setToolTip(tr("Show playback controls"));
  fullscreen_button_ = button(tr("⛶  Fullscreen"), false);
  connect(online_button_, &QPushButton::clicked, this, &NowPlayingStage::find_online_lyrics);
  connect(layout_button_, &QPushButton::toggled, this, [this](bool on) {
    set_layout(on ? Layout::Album : Layout::Lyrics);
  });
  connect(lyrics_button_, &QPushButton::toggled, this, [this](bool on) {
    set_layout(on ? (layout_button_->isChecked() ? Layout::Album : Layout::Lyrics) : Layout::Cover);
  });
  connect(controls_button_, &QPushButton::toggled, this, &NowPlayingStage::set_controls_enabled);
  connect(fullscreen_button_, &QPushButton::clicked, this, [this] { emit fullscreenRequested(!fullscreen_); });

  auto* names = new QVBoxLayout;
  names->setSpacing(2);
  names->addWidget(title_);
  names->addWidget(artist_);
  names->addStretch();
  auto* top = new QHBoxLayout;
  top->setSpacing(12);
  top->addWidget(cover_, 0, Qt::AlignTop);
  top->addSpacing(4);
  top->addLayout(names, 1);
  for (auto* b : {online_button_, lyrics_button_, layout_button_, controls_button_, fullscreen_button_}) top->addWidget(b, 0, Qt::AlignTop);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 20, 24, 0);
  layout->addLayout(top);
  layout->addStretch();

  // Playback controls, floating above the spectrum while fullscreen.
  controls_ = new QWidget(this);
  controls_->setObjectName("stage_controls");
  controls_->setAttribute(Qt::WA_StyledBackground);
  prev_button_ = new IconButton(Glyph::Prev, 40, 22, controls_);
  play_button_ = new IconButton(Glyph::Play, 48, 24, controls_);
  play_button_->set_look(IconButton::Look::Round);
  next_button_ = new IconButton(Glyph::Next, 40, 22, controls_);
  prev_button_->setToolTip(tr("Previous"));
  play_button_->setToolTip(tr("Play / Pause"));
  next_button_->setToolTip(tr("Next"));
  for (auto* b : {prev_button_, play_button_, next_button_}) b->set_on_dark(true);
  elapsed_ = new QLabel("0:00", controls_);
  remaining_ = new QLabel("0:00", controls_);
  for (auto* l : {elapsed_, remaining_}) {
    l->setObjectName("stage_time");
    l->setFixedWidth(44);
  }
  elapsed_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  seek_ = new SeekSlider(controls_);
  seek_->setObjectName("stage_seek");
  seek_->setFocusPolicy(Qt::NoFocus);
  seek_->setRange(0, 0);
  // Buttons beside the seek bar (Lyrics layout), or centred under it (Album layout).
  auto* buttons = new QWidget(controls_);
  buttons_layout_ = new QHBoxLayout(buttons);
  buttons_layout_->setContentsMargins(0, 0, 0, 0);
  buttons_layout_->addStretch();
  buttons_layout_->addWidget(prev_button_);
  buttons_layout_->addWidget(play_button_);
  buttons_layout_->addWidget(next_button_);
  buttons_layout_->addStretch();
  auto* timeline = new QWidget(controls_);
  auto* timeline_layout = new QHBoxLayout(timeline);
  timeline_layout->setContentsMargins(0, 0, 0, 0);
  timeline_layout->setSpacing(8);
  timeline_layout->addWidget(elapsed_);
  timeline_layout->addWidget(seek_, 1);
  timeline_layout->addWidget(remaining_);
  controls_layout_ = new QBoxLayout(QBoxLayout::LeftToRight, controls_);
  controls_layout_->addWidget(buttons);
  controls_layout_->addWidget(timeline, 1);
  connect(prev_button_, &IconButton::clicked, this, &NowPlayingStage::previousRequested);
  connect(play_button_, &IconButton::clicked, this, &NowPlayingStage::playPauseRequested);
  connect(next_button_, &IconButton::clicked, this, &NowPlayingStage::nextRequested);
  connect(seek_, &QSlider::sliderPressed, this, [this] { seek_dragging_ = true; });
  connect(seek_, &QSlider::sliderMoved, this, [this](int v) { elapsed_->setText(time_text(std::chrono::milliseconds(v))); });
  connect(seek_, &QSlider::sliderReleased, this, [this] {
    seek_dragging_ = false;
    const std::chrono::milliseconds at(seek_->sliderPosition());
    emit seekRequested(at);
    set_position(at, state_);
  });
  controls_->hide();

  connect(&lyrics_service_, &LyricsService::fetched, this, [this](TrackId id, bool found, const QString& message) {
    if (!track_.id || id != track_.id) return;
    searching_ = false;
    if (found) {
      reload_lyrics();
    } else {
      lyric_status_ = message;
      update_chrome();
      update();
    }
  });

  animation_ = new QTimer(this);
  animation_->setTimerType(Qt::PreciseTimer);
  animation_->setInterval(16);
  connect(animation_, &QTimer::timeout, this, &NowPlayingStage::advance);
  samples_.resize(SpectrumAnalyzer::kFftSize);
  set_track(nullptr);
}

void NowPlayingStage::set_track(const Track* track) {
  track_ = track ? *track : Track{};
  position_ = std::chrono::milliseconds{0};
  position_clock_.invalidate();
  searching_ = false;
  background_ = {};
  blurred_cover_ = {};
  cover_art_ = {};
  tint_ = theme().accent;
  cover_->clear();
  if (!track) {
    track_title_.clear();
    track_artist_.clear();
    track_album_.clear();
    title_->setText(tr("Nothing playing"));
    artist_->clear();
  } else {
    track_title_ = track->tags.title.empty() ? from_path(track->file.path.stem()) : qs(track->tags.title);
    track_artist_ = qs(track->tags.artist_display());
    track_album_ = qs(track->tags.album);
    title_->setText(track_title_);
    artist_->setText(track_artist_);
    if (track->art) {
      cover_art_ = covers_.get(track->art, 900);
      if (!cover_art_.isNull()) {
        const QImage small = cover_art_.toImage().convertToFormat(QImage::Format_RGB32)
                                 .scaled(160, 160, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        blurred_cover_ = blur_image(small, 8);
        tint_ = cover_tint(small);
        cover_->setPixmap(rounded_cover(cover_art_, cover_->width(), devicePixelRatioF()));
      }
    }
  }
  if (blurred_cover_.isNull()) {  // no art: a soft wash of the theme accent instead
    QImage wash(3, 3, QImage::Format_RGB32);
    const QColor dark(10, 12, 20), accent = theme().accent;
    const double amounts[3][3] = {{0.45, 0.18, 0.30}, {0.12, 0.28, 0.08}, {0.32, 0.10, 0.22}};
    for (int y = 0; y < 3; ++y)
      for (int x = 0; x < 3; ++x) wash.setPixel(x, y, mix(dark, accent, amounts[y][x]).rgb());
    blurred_cover_ = blur_image(wash.scaled(96, 96, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), 8);
  }
  const auto duration = track_.audio.duration;
  seek_->setRange(0, static_cast<int>(duration.count()));
  seek_->setEnabled(track_.id && duration.count() > 0);
  seek_->setValue(0);
  elapsed_->setText("0:00");
  remaining_->setText(time_text(duration));
  reload_lyrics();
}

void NowPlayingStage::reload_lyrics() {
  const auto file = track_.id ? lyrics_service_.find(track_.file.path) : std::nullopt;
  has_lyrics_file_ = file.has_value();
  if (!track_.id) {
    set_lyrics({}, tr("Start a track to show its lyrics and visualizer."));
  } else if (!file) {
    set_lyrics({}, searching_ ? tr("Searching LRCLIB…") : tr("No lyrics for this song yet."));
  } else {
    QFile f(*file);
    auto parsed = f.open(QIODevice::ReadOnly | QIODevice::Text) ? parse_lrc(QString::fromUtf8(f.readAll())) : std::vector<LyricLine>{};
    const bool empty = parsed.empty();
    set_lyrics(std::move(parsed), empty ? tr("This song's lyrics file has no timestamps.") : QString());
  }
  update_chrome();
}

void NowPlayingStage::set_position(std::chrono::milliseconds position, playback::PlayState state) {
  if (position_ == position && state_ == state) return;
  position_ = position;
  state_ = state;
  position_clock_.start();
  play_button_->set_glyph(state == playback::PlayState::Playing ? Glyph::Pause : Glyph::Play);
  if (!seek_dragging_) {
    seek_->setValue(static_cast<int>(position.count()));
    elapsed_->setText(time_text(position));
  }
  update();
}

void NowPlayingStage::set_fullscreen(bool fullscreen) {
  fullscreen_ = fullscreen;
  fullscreen_button_->setText(fullscreen ? tr("×  Exit fullscreen") : tr("⛶  Fullscreen"));
  update_chrome();
  if (fullscreen) QTimer::singleShot(0, this, [this] { setFocus(); });
}

void NowPlayingStage::set_layout(Layout layout) {
  if (layout_ == layout) return;
  layout_ = layout;
  update_chrome();
  update();
}

void NowPlayingStage::set_controls_enabled(bool on) {
  if (controls_enabled_ == on) return;
  controls_enabled_ = on;
  update_chrome();
  update();
}

void NowPlayingStage::update_chrome() {
  const bool album = layout_ != Layout::Lyrics;
  cover_->setVisible(!album && !cover_art_.isNull());
  title_->setVisible(!album || !track_.id);
  artist_->setVisible(!album);
  online_button_->setVisible(track_.id && !has_lyrics_file_ && layout_ != Layout::Cover);
  layout_button_->setVisible(layout_ != Layout::Cover);
  online_button_->setEnabled(!searching_ && !track_title_.isEmpty() && !track_artist_.isEmpty());
  online_button_->setText(searching_ ? tr("Searching…") : tr("Find lyrics online"));
  controls_button_->setVisible(fullscreen_);
  {
    const QSignalBlocker a(layout_button_), b(controls_button_), l(lyrics_button_);
    if (layout_ != Layout::Cover) layout_button_->setChecked(album);
    lyrics_button_->setChecked(layout_ != Layout::Cover);
    controls_button_->setChecked(controls_enabled_);
  }
  controls_->setVisible(fullscreen_ && controls_enabled_);
  place_controls();
  lyric_layout_size_ = {};
}

void NowPlayingStage::find_online_lyrics() {
  if (!track_.id || searching_) return;
  searching_ = true;
  lyric_status_ = tr("Searching LRCLIB…");
  update_chrome();
  update();
  lyrics_service_.fetch({&track_});
}

void NowPlayingStage::set_lyrics(std::vector<LyricLine> lines, const QString& message) {
  lines_ = std::move(lines);
  hovered_line_ = -1;
  unsetCursor();
  lyric_layout_size_ = {};
  snap_scroll_ = true;
  lyric_status_ = message;
  update();
}

int NowPlayingStage::current_line() const {
  const auto at = playhead();
  const auto it = std::upper_bound(lines_.begin(), lines_.end(), at,
                                   [](auto pos, const LyricLine& line) { return pos < line.time; });
  return it == lines_.begin() ? -1 : static_cast<int>(std::distance(lines_.begin(), it)) - 1;
}

// The engine position arrives a few times a second; between updates, run the clock forward so
// lyric lines change on time.
std::chrono::milliseconds NowPlayingStage::playhead() const {
  if (state_ != playback::PlayState::Playing || !position_clock_.isValid()) return position_;
  return position_ + std::chrono::milliseconds{std::min<qint64>(position_clock_.elapsed(), 1000)};
}

void NowPlayingStage::showEvent(QShowEvent*) {
  frame_clock_.start();
  snap_scroll_ = true;
  animation_->start();
}

void NowPlayingStage::hideEvent(QHideEvent*) { animation_->stop(); }

void NowPlayingStage::resizeEvent(QResizeEvent*) {
  background_ = {};
  place_controls();
}

void NowPlayingStage::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Space && event->modifiers() == Qt::NoModifier) {
    emit playPauseRequested();
    return event->accept();
  }
  QWidget::keyPressEvent(event);  // Escape reaches the fullscreen dialog, which closes
}

int NowPlayingStage::line_at(QPoint pos) const {
  if (layout_ == Layout::Cover) return -1;
  const QRect area = lyrics_area();
  if (!area.contains(pos) || line_tops_.size() != lines_.size()) return -1;
  const double center_y = area.center().y();
  for (std::size_t i = 0; i < lines_.size(); ++i) {
    const double h = line_heights_[i];
    const double y = center_y + (line_tops_[i] + h / 2 - scroll_);
    if (std::abs(pos.y() - y) <= h / 2 + 6) return static_cast<int>(i);
  }
  return -1;
}

void NowPlayingStage::mousePressEvent(QMouseEvent* event) {
  setFocus();
  const int line = event->button() == Qt::LeftButton && track_.id ? line_at(event->position().toPoint()) : -1;
  if (line < 0) return QWidget::mousePressEvent(event);
  const auto at = lines_[static_cast<std::size_t>(line)].time;
  emit seekRequested(at);
  set_position(at, state_);  // move the lyrics now rather than on the next position update
  event->accept();
}

void NowPlayingStage::mouseMoveEvent(QMouseEvent* event) {
  const int line = track_.id ? line_at(event->position().toPoint()) : -1;
  if (line != hovered_line_) {
    hovered_line_ = line;
    if (line >= 0) setCursor(Qt::PointingHandCursor);
    else unsetCursor();
    update();
  }
  QWidget::mouseMoveEvent(event);
}

void NowPlayingStage::leaveEvent(QEvent*) {
  hovered_line_ = -1;
  unsetCursor();
  update();
}

QRect NowPlayingStage::spectrum_area() const {
  const int h = std::clamp(height() / 7, 56, 150);
  return QRect(0, height() - h, width(), h);
}

void NowPlayingStage::place_controls() {
  if (layout_ != Layout::Lyrics) {
    controls_layout_->setDirection(QBoxLayout::TopToBottom);
    controls_layout_->setContentsMargins(0, 0, 0, 0);
    controls_layout_->setSpacing(4);
    buttons_layout_->setSpacing(22);
    // The timeline sits above the buttons, as on a phone.
    if (controls_layout_->indexOf(seek_->parentWidget()) != 0) {
      controls_layout_->removeWidget(seek_->parentWidget());
      controls_layout_->insertWidget(0, seek_->parentWidget());
    }
    elapsed_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);  // flush with the cover's edges
    remaining_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    controls_->setGeometry(album_geometry().controls);
  } else {
    controls_layout_->setDirection(QBoxLayout::LeftToRight);
    controls_layout_->setContentsMargins(14, 8, 22, 8);
    controls_layout_->setSpacing(16);
    buttons_layout_->setSpacing(8);
    if (controls_layout_->indexOf(seek_->parentWidget()) != 1) {
      controls_layout_->removeWidget(seek_->parentWidget());
      controls_layout_->addWidget(seek_->parentWidget(), 1);
    }
    elapsed_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    remaining_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    const int w = std::min(760, width() - 48), h = 64;
    controls_->setGeometry((width() - w) / 2, spectrum_area().top() - h - 4, w, h);
  }
  controls_->raise();
}

NowPlayingStage::AlbumGeometry NowPlayingStage::album_geometry() const {
  const QRect column = album_column();
  const bool controls = fullscreen_ && controls_enabled_;
  const int controls_h = controls ? 96 : 0;
  constexpr int kCoverGap = 34;  // between the cover and the title
  auto text_height = [](int title_px) { return static_cast<int>(kCoverGap + title_px * 1.3 + title_px * 0.6 * 1.5); };
  AlbumGeometry g;
  int cover = std::min(static_cast<int>(column.width() * 0.62),
                       column.height() - text_height(std::clamp(column.width() / 14, 18, 44)) - controls_h - 12);
  cover = std::max(cover, 80);
  g.title_px = std::clamp(column.width() / 15, 18, 44);
  g.artist_px = std::max(14, static_cast<int>(g.title_px * 0.6));
  const int text_h = text_height(g.title_px);
  const int block = cover + text_h + (controls ? controls_h + 12 : 0);
  const int left = column.left() + (column.width() - cover) / 2;
  const int top = column.top() + std::max(0, (column.height() - block) / 2);
  g.cover = QRect(left, top, cover, cover);
  g.column_width = column.width();
  g.text_top = top + cover + kCoverGap;
  if (controls) g.controls = QRect(left, top + cover + text_h + 12, cover, controls_h);
  return g;
}

int NowPlayingStage::header_bottom() const {
  int bottom = fullscreen_button_->geometry().bottom();
  for (const QWidget* w : std::initializer_list<const QWidget*>{cover_, title_, artist_})
    if (w->isVisibleTo(this)) bottom = std::max(bottom, w->geometry().bottom());
  return bottom + 12;
}

QRect NowPlayingStage::content_area() const {
  const int top = header_bottom();
  const bool bar_above_spectrum = layout_ == Layout::Lyrics && controls_->isVisibleTo(this);
  const int bottom = (bar_above_spectrum ? controls_->geometry().top() : spectrum_area().top()) - 8;
  return QRect(32, top, width() - 64, std::max(60, bottom - top));
}

QRect NowPlayingStage::album_column() const {
  const QRect c = content_area();
  if (layout_ == Layout::Cover) return c;  // no lyrics: the cover takes the middle
  return QRect(c.left() + 24, c.top(), static_cast<int>(c.width() * 0.4), c.height());
}

QRect NowPlayingStage::lyrics_area() const {
  const QRect c = content_area();
  if (layout_ == Layout::Lyrics) return c;
  const int left = album_column().right() + std::max(32, c.width() / 18);
  return QRect(left, c.top(), c.right() - left - 16, c.height());
}

int NowPlayingStage::lyric_pixel_size() const {
  const QRect area = lyrics_area();
  if (layout_ != Layout::Lyrics) return std::clamp(std::min(area.height() / 10, area.width() / 14), 20, 46);
  return std::clamp(area.height() / 9, 22, 54);
}

void NowPlayingStage::layout_lyrics() {
  const QRect area = lyrics_area();
  if (lyric_layout_size_ == area.size()) return;
  lyric_layout_size_ = area.size();
  line_tops_.clear();
  line_heights_.clear();
  const QFont font = lyric_font(this->font(), lyric_pixel_size());
  const QFontMetrics metrics(font);
  const int gap = font.pixelSize() * 3 / 5;
  const int align = layout_ != Layout::Lyrics ? Qt::AlignLeft : Qt::AlignHCenter;
  int y = 0;
  for (const auto& line : lines_) {
    const QRect r = metrics.boundingRect(QRect(0, 0, area.width(), 100000), align | Qt::TextWordWrap, line.text);
    line_tops_.push_back(y);
    line_heights_.push_back(r.height());
    y += r.height() + gap;
  }
  snap_scroll_ = true;  // positions changed; don't animate across a re-layout
}

double NowPlayingStage::lyric_target() const {
  if (lines_.empty() || line_tops_.empty()) return 0;
  const int active = current_line();
  if (active < 0) return line_tops_[0] - line_heights_[0];  // before the first line: it waits just below centre
  return line_tops_[static_cast<std::size_t>(active)] + line_heights_[static_cast<std::size_t>(active)] / 2.0;
}

void NowPlayingStage::advance() {
  const float dt = frame_clock_.isValid() ? static_cast<float>(frame_clock_.restart()) / 1000.0f : 0.016f;
  const bool playing = state_ == playback::PlayState::Playing;
  if (playing) time_ += dt;

  const auto bands = static_cast<std::size_t>(std::clamp(spectrum_area().width() / 22, 16, 64));
  int rate = 0;
  if (playing && tap_) rate = tap_(samples_);
  spectrum_.update(rate > 0 ? std::span<const float>(samples_) : std::span<const float>{}, rate, bands, dt);

  layout_lyrics();
  const double target = lyric_target();
  const double before = scroll_;
  if (snap_scroll_) {
    scroll_ = target;
    snap_scroll_ = false;
  } else {
    scroll_ += (target - scroll_) * (1.0 - std::exp(-static_cast<double>(dt) * 7.5));
    if (std::abs(target - scroll_) < 0.25) scroll_ = target;
  }

  const bool settled = !playing && scroll_ == before && spectrum_.bass() < 0.002f &&
                       std::all_of(spectrum_.peaks().begin(), spectrum_.peaks().end(), [](float v) { return v < 0.002f; });
  if (!settled) update();
}

void NowPlayingStage::paint_background(QPainter& p) {
  const QRect canvas = rect();
  const QSize size = canvas.size() * 1.12;
  if (background_.isNull() || background_.size() != size) {
    QImage scaled = blurred_cover_.scaled(size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    background_ = QPixmap::fromImage(scaled.copy((scaled.width() - size.width()) / 2, (scaled.height() - size.height()) / 2,
                                                 size.width(), size.height()));
  }
  // A slow drift, so the backdrop feels alive without drawing attention.
  const double slack_x = (background_.width() - canvas.width()) / 2.0, slack_y = (background_.height() - canvas.height()) / 2.0;
  const int dx = static_cast<int>(std::lround(-slack_x - slack_x * 0.9 * std::sin(time_ * 0.045)));
  const int dy = static_cast<int>(std::lround(-slack_y - slack_y * 0.9 * std::cos(time_ * 0.032)));
  p.drawPixmap(dx, dy, background_);

  QLinearGradient shade(0, 0, 0, canvas.height());
  shade.setColorAt(0.0, QColor(6, 8, 14, 165));
  shade.setColorAt(0.45, QColor(6, 8, 14, 120));
  shade.setColorAt(1.0, QColor(6, 8, 14, 215));
  p.fillRect(canvas, shade);

  const QRect spectrum = spectrum_area();
  QRadialGradient glow(QPointF(canvas.center().x(), spectrum.bottom()), canvas.width() * 0.6);
  QColor hot = tint_;
  hot.setAlpha(static_cast<int>(18 + spectrum_.bass() * 120));
  QColor cold = tint_;
  cold.setAlpha(0);
  glow.setColorAt(0, hot);
  glow.setColorAt(1, cold);
  p.save();
  p.setCompositionMode(QPainter::CompositionMode_Screen);
  p.fillRect(canvas, glow);
  p.restore();

  QRadialGradient vignette(QPointF(canvas.center()), std::max(canvas.width(), canvas.height()) * 0.75);
  vignette.setColorAt(0.55, QColor(0, 0, 0, 0));
  vignette.setColorAt(1.0, QColor(0, 0, 0, 130));
  p.fillRect(canvas, vignette);
  p.drawTiledPixmap(canvas, grain());
}

void NowPlayingStage::paint_album(QPainter& p, const QRect&) {
  if (!track_.id) return;
  const AlbumGeometry g = album_geometry();
  const QRect cover_rect = g.cover;
  const int cover = cover_rect.width();

  p.save();
  p.setPen(Qt::NoPen);
  p.setClipRect(cover_rect);
  if (!cover_art_.isNull()) {
    const QSizeF src = cover_art_.deviceIndependentSize();
    const qreal side = std::min(src.width(), src.height());
    const QRectF source((src.width() - side) / 2, (src.height() - side) / 2, side, side);
    p.drawPixmap(QRectF(cover_rect), cover_art_,
                 QRectF(source.topLeft() * cover_art_.devicePixelRatio(), source.size() * cover_art_.devicePixelRatio()));
  } else {
    QLinearGradient fill(cover_rect.topLeft(), cover_rect.bottomRight());
    fill.setColorAt(0, mix(QColor(20, 22, 30), tint_, 0.45));
    fill.setColorAt(1, QColor(14, 16, 22));
    p.fillRect(cover_rect, fill);
    const int glyph = cover / 3;
    paint_glyph(p, Glyph::Note, QRectF(cover_rect.center().x() - glyph / 2.0, cover_rect.center().y() - glyph / 2.0, glyph, glyph),
                QColor(255, 255, 255, 120));
  }
  p.restore();

  // Title and artist, centred under the cover.
  int y = g.text_top;
  auto line = [&](const QFont& font, const QColor& color, const QString& text, double spacing) {
    if (text.isEmpty()) return;
    p.setFont(font);
    p.setPen(color);
    const int h = static_cast<int>(font.pixelSize() * spacing);
    // Centred on the cover, but free to run wider than it, up to the column.
    const int w = g.column_width;
    const QString elided = QFontMetrics(font).elidedText(text, Qt::ElideRight, w);
    p.drawText(QRect(cover_rect.center().x() - w / 2, y, w, h), Qt::AlignHCenter | Qt::AlignVCenter, elided);
    y += h;
  };
  line(lyric_font(this->font(), g.title_px), Qt::white, track_title_, 1.3);
  QFont artist_font = this->font();
  artist_font.setPixelSize(g.artist_px);
  artist_font.setWeight(QFont::Medium);
  line(artist_font, QColor(255, 255, 255, 170), track_artist_, 1.5);
}

void NowPlayingStage::paint_lyrics(QPainter& p, const QRect& area) {
  const bool left = layout_ != Layout::Lyrics;
  const QFont font = lyric_font(this->font(), lyric_pixel_size());
  p.setFont(font);
  const double center_y = area.center().y();

  if (lines_.empty() && !track_.id) {
    // Nothing playing: the hint sits in the middle of the stage, whatever the layout.
    QFont small = this->font();
    small.setPixelSize(std::clamp(height() / 28, 16, 24));
    small.setWeight(QFont::Medium);
    p.setFont(small);
    p.setPen(QColor(255, 255, 255, 170));
    p.drawText(rect().adjusted(40, 0, -40, 0), Qt::AlignCenter | Qt::TextWordWrap, lyric_status_);
    return;
  }
  if (lines_.empty()) {
    QFont small = this->font();
    small.setPixelSize(std::clamp(area.height() / 14, 16, 26));
    small.setWeight(QFont::Medium);
    p.setFont(small);
    p.setPen(QColor(255, 255, 255, 170));
    p.drawText(left ? area : area.adjusted(40, 0, -40, 0), (left ? Qt::AlignLeft | Qt::AlignVCenter : Qt::AlignCenter) | Qt::TextWordWrap,
               lyric_status_);
    return;
  }

  const double pitch = font.pixelSize() * 1.6;  // roughly one line plus its gap
  const int flags = (left ? Qt::AlignLeft : Qt::AlignHCenter) | Qt::AlignVCenter | Qt::TextWordWrap;
  p.save();
  p.setClipRect(area.adjusted(-32, -8, 32, 8));
  for (std::size_t i = 0; i < lines_.size(); ++i) {
    const double h = line_heights_[i];
    const double y = center_y + (line_tops_[i] + h / 2 - scroll_);
    if (y + h < area.top() - h || y - h > area.bottom() + h) continue;
    const double distance = std::abs(y - center_y);
    const double emphasis = smoothstep(1.0 - distance / pitch);
    const double edge = std::pow(std::clamp(1.0 - distance / (area.height() * 0.55), 0.0, 1.0), 1.4);
    const double scale = 0.84 + 0.16 * emphasis;
    const double hover = static_cast<int>(i) == hovered_line_ ? 0.4 : 0.0;
    const int alpha = static_cast<int>(255 * std::min(1.0, 0.34 + hover + 0.66 * emphasis) * edge);
    if (alpha <= 2) continue;

    // Scale around the line's anchor: its centre, or its left edge in the Album layout.
    const QRectF box(left ? 0.0 : -area.width() / 2.0, -h / 2, area.width(), h);
    p.save();
    p.translate(left ? area.left() : area.center().x(), y);
    p.scale(scale, scale);
    p.setPen(QColor(255, 255, 255, alpha));
    p.drawText(box, flags, lines_[i].text);
    p.restore();
  }
  p.restore();
}

void NowPlayingStage::paint_spectrum(QPainter& p, const QRect& area) {
  const auto& levels = spectrum_.levels();
  const auto& peaks = spectrum_.peaks();
  if (levels.empty()) return;
  const int half = static_cast<int>(levels.size());
  const int total = half * 2;
  const double slot = static_cast<double>(area.width()) / total;
  const double bar_w = std::max(2.0, slot * 0.6);
  const double floor = area.top() + area.height();  // the window's bottom edge
  const double max_h = area.height() - 8;

  QLinearGradient body(0, floor, 0, area.top());
  QColor low = tint_, high = mix(tint_, Qt::white, 0.2);
  low.setAlpha(150);
  high.setAlpha(245);
  body.setColorAt(0, low);
  body.setColorAt(1, high);
  const QColor cap = mix(tint_, Qt::white, 0.45);

  p.setPen(Qt::NoPen);
  for (int i = 0; i < total; ++i) {
    // Bass in the middle, treble spreading out to both edges.
    const auto band = static_cast<std::size_t>(i < half ? half - 1 - i : i - half);
    const double h = std::max(3.0, levels[band] * max_h);
    const double x = area.left() + i * slot + (slot - bar_w) / 2;
    p.setBrush(body);
    // Rounded on top only: the rounded bottom hangs off the edge of the window.
    p.drawRoundedRect(QRectF(x, floor - h, bar_w, h + bar_w), bar_w / 2, bar_w / 2);
    if (peaks[band] > 0.03) {
      QColor c = cap;
      c.setAlpha(static_cast<int>(110 + 120 * peaks[band]));
      p.setBrush(c);
      p.drawRoundedRect(QRectF(x, floor - peaks[band] * max_h - 6, bar_w, 2.5), 1.25, 1.25);
    }
  }
}

void NowPlayingStage::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  p.setRenderHint(QPainter::TextAntialiasing);
  paint_background(p);
  layout_lyrics();
  if (layout_ != Layout::Lyrics) paint_album(p, album_column());
  if (layout_ != Layout::Cover || !track_.id) paint_lyrics(p, lyrics_area());  // (the nothing-playing hint)
  paint_spectrum(p, spectrum_area());
}

}  // namespace bh::ui
