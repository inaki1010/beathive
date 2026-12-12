#include "ui/now_playing_stage.hpp"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "core/util/text.hpp"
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

NowPlayingStage::NowPlayingStage(CoverCache& covers, QWidget* parent) : QWidget(parent), covers_(covers) {
  setObjectName("now_playing_stage");
  setAttribute(Qt::WA_StyledBackground);
  setMinimumSize(520, 360);

  title_ = new QLabel(this);
  title_->setObjectName("stage_title");
  artist_ = new QLabel(this);
  artist_->setObjectName("stage_artist");
  status_ = new QLabel(this);
  status_->setObjectName("stage_status");
  status_->setWordWrap(true);
  status_->setTextInteractionFlags(Qt::TextSelectableByMouse);

  online_button_ = new QPushButton(tr("Find lyrics online"), this);
  online_button_->setCursor(Qt::PointingHandCursor);
  online_button_->setEnabled(false);
  fullscreen_button_ = new QPushButton(tr("⛶  Fullscreen"), this);
  fullscreen_button_->setCursor(Qt::PointingHandCursor);
  connect(online_button_, &QPushButton::clicked, this, &NowPlayingStage::find_online_lyrics);
  connect(fullscreen_button_, &QPushButton::clicked, this, [this] { emit fullscreenRequested(!fullscreen_); });

  auto* top = new QHBoxLayout;
  top->addWidget(title_, 1);
  top->addWidget(fullscreen_button_);
  auto* bottom = new QHBoxLayout;
  bottom->addWidget(status_, 1);
  bottom->addWidget(online_button_);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 20, 24, 18);
  layout->addLayout(top);
  layout->addWidget(artist_);
  layout->addStretch();
  layout->addLayout(bottom);

  animation_ = new QTimer(this);
  animation_->setInterval(50);
  connect(animation_, &QTimer::timeout, this, [this] { ++animation_frame_; update(); });
  animation_->start();
  set_track(nullptr);
}

void NowPlayingStage::set_track(const Track* track) {
  ++request_generation_;
  if (reply_) {
    reply_->abort();
    reply_->deleteLater();
    reply_.clear();
  }
  track_id_ = track ? track->id : TrackId{};
  position_ = std::chrono::milliseconds{0};
  lines_.clear();
  blurred_cover_ = {};
  if (!track) {
    track_title_.clear();
    track_artist_.clear();
    track_album_.clear();
    current_path_.clear();
    duration_ = std::chrono::milliseconds{0};
    title_->setText(tr("Nothing playing"));
    artist_->clear();
    lyric_status_ = tr("Start a track to show its lyrics and visualizer.");
    online_button_->setEnabled(false);
  } else {
    current_path_ = track->file.path;
    duration_ = track->audio.duration;
    track_title_ = track->tags.title.empty() ? from_path(track->file.path.stem()) : qs(track->tags.title);
    track_artist_ = qs(track->tags.artist_display());
    track_album_ = qs(track->tags.album);
    title_->setText(track_title_);
    artist_->setText(track_artist_);
    online_button_->setEnabled(!track_title_.isEmpty() && !track_artist_.isEmpty());
    if (track->art) {
      const QPixmap cover = covers_.get(track->art, 500);
      if (!cover.isNull()) {
        const QImage small = cover.toImage().scaled(56, 56, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        blurred_cover_ = QPixmap::fromImage(small).scaled(900, 700, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
      }
    }
    load_local_lyrics();
  }
  status_->setText(lyric_status_);
  update();
}

void NowPlayingStage::set_position(std::chrono::milliseconds position, playback::PlayState state) {
  if (position_ == position && state_ == state) return;
  position_ = position;
  state_ = state;
  update();
}

void NowPlayingStage::set_fullscreen(bool fullscreen) {
  fullscreen_ = fullscreen;
  fullscreen_button_->setText(fullscreen ? tr("×  Exit fullscreen") : tr("⛶  Fullscreen"));
}

void NowPlayingStage::load_local_lyrics() {
  const QFileInfo info(from_path(current_path_));
  const QString base = info.dir().filePath(info.completeBaseName());
  const QString candidates[] = {base + ".lrc", from_path(current_path_) + ".lrc"};
  for (const QString& path : candidates) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
    const auto parsed = parse_lrc(QString::fromUtf8(file.readAll()));
    if (parsed.empty()) continue;
    set_lyrics(parsed, tr("Synced lyrics loaded from %1").arg(QFileInfo(path).fileName()));
    return;
  }
  set_lyrics({}, tr("No local timed lyrics. Add a same-name .lrc file, or search LRCLIB online."));
}

void NowPlayingStage::find_online_lyrics() {
  if (track_title_.isEmpty() || track_artist_.isEmpty()) return;
  if (reply_) {
    reply_->abort();
    reply_->deleteLater();
  }
  const auto generation = ++request_generation_;
  QUrl url(QStringLiteral("https://lrclib.net/api/get"));
  QUrlQuery query;
  query.addQueryItem("track_name", track_title_);
  query.addQueryItem("artist_name", track_artist_);
  if (!track_album_.isEmpty()) query.addQueryItem("album_name", track_album_);
  if (duration_.count() > 0) query.addQueryItem("duration", QString::number(duration_.count() / 1000.0, 'f', 3));
  url.setQuery(query);
  QNetworkRequest request(url);
  request.setRawHeader("User-Agent", "BeatHive/0.1 (desktop music player)");
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  set_lyrics({}, tr("Searching LRCLIB. Track title, artist, album and duration are sent to the lyrics service."));
  online_button_->setEnabled(false);
  reply_ = network_.get(request);
  auto* reply = reply_.data();
  connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
    const QByteArray payload = reply->readAll();
    const auto error = reply->error();
    reply->deleteLater();
    if (generation != request_generation_) return;
    reply_.clear();
    online_button_->setEnabled(!track_title_.isEmpty() && !track_artist_.isEmpty());
    if (error != QNetworkReply::NoError) {
      set_lyrics({}, tr("Could not retrieve lyrics from LRCLIB: %1").arg(reply->errorString()));
      return;
    }
    const auto document = QJsonDocument::fromJson(payload);
    const QString synced = document.object().value("syncedLyrics").toString();
    auto parsed = parse_lrc(synced);
    if (parsed.empty()) {
      set_lyrics({}, tr("LRCLIB has no timed lyrics for this track."));
      return;
    }
    set_lyrics(std::move(parsed), tr("Timed lyrics from LRCLIB"));
  });
}

void NowPlayingStage::set_lyrics(std::vector<LyricLine> lines, const QString& message) {
  lines_ = std::move(lines);
  lyric_status_ = message;
  status_->setText(message);
  update();
}

int NowPlayingStage::current_line() const {
  const auto it = std::upper_bound(lines_.begin(), lines_.end(), position_,
                                   [](auto pos, const LyricLine& line) { return pos < line.time; });
  return it == lines_.begin() ? -1 : static_cast<int>(std::distance(lines_.begin(), it)) - 1;
}

void NowPlayingStage::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  const QRect canvas = rect();
  if (!blurred_cover_.isNull()) p.drawPixmap(canvas, blurred_cover_);
  else {
    QLinearGradient gradient(canvas.topLeft(), canvas.bottomRight());
    gradient.setColorAt(0, theme().panel);
    gradient.setColorAt(1, theme().bg);
    p.fillRect(canvas, gradient);
  }
  p.fillRect(canvas, QColor(8, 10, 18, 205));

  const int active = current_line();
  const int center_y = height() / 2;
  for (int delta = -2; delta <= 2; ++delta) {
    const int idx = active + delta;
    if (idx < 0 || idx >= static_cast<int>(lines_.size())) continue;
    const int alpha = delta == 0 ? 255 : delta == -1 || delta == 1 ? 145 : 72;
    QFont font = p.font();
    font.setPixelSize(delta == 0 ? 30 : 21);
    font.setWeight(delta == 0 ? QFont::DemiBold : QFont::Normal);
    p.setFont(font);
    QColor color = delta == 0 ? theme().text : theme().dim;
    color.setAlpha(alpha);
    p.setPen(color);
    const int y = center_y + delta * 54;
    const QString lyric = fontMetrics().elidedText(lines_[static_cast<std::size_t>(idx)].text, Qt::ElideRight, width() - 100);
    p.drawText(QRect(48, y - 26, width() - 96, 52), Qt::AlignCenter, lyric);
  }
  if (lines_.empty()) {
    p.setPen(theme().text);
    QFont font = p.font();
    font.setPixelSize(19);
    p.setFont(font);
    p.drawText(QRect(60, center_y - 55, width() - 120, 110), Qt::AlignCenter | Qt::TextWordWrap, lyric_status_);
  }

  const int count = std::max(24, width() / 18);
  const int base_y = height() - 82;
  const double phase = static_cast<double>(animation_frame_) * 0.08 + static_cast<double>(position_.count()) * 0.002;
  p.setPen(Qt::NoPen);
  for (int i = 0; i < count; ++i) {
    const double wave = std::abs(std::sin(phase + i * 0.23) * std::cos(phase * 0.47 + i * 0.071));
    const int bar_h = state_ == playback::PlayState::Playing ? 5 + static_cast<int>(wave * 43) : 5 + static_cast<int>(wave * 9);
    QColor color = theme().accent;
    color.setAlpha(75 + static_cast<int>(wave * 115));
    p.setBrush(color);
    const qreal x = 24.0 + static_cast<qreal>(i) * (width() - 48.0) / count;
    p.drawRoundedRect(QRectF(x, base_y - bar_h, 4, bar_h), 2, 2);
  }
}

}  // namespace bh::ui
