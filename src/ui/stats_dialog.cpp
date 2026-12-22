#include "ui/stats_dialog.hpp"

#include <QButtonGroup>
#include <QDate>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMap>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QToolTip>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "ui/glyphs.hpp"
#include "ui/qt_util.hpp"
#include "ui/theme.hpp"

namespace bh::ui {

QString listening_time(std::chrono::milliseconds t) {
  const auto min = std::chrono::duration_cast<std::chrono::minutes>(t).count();
  return min >= 60 ? QObject::tr("%1 h %2 min").arg(min / 60).arg(min % 60) : QObject::tr("%1 min").arg(min);
}

namespace {
QString plays_text(int n) { return n == 1 ? QObject::tr("1 play") : QObject::tr("%1 plays").arg(n); }

// The next "round" number at or above v (1, 2, 5 × 10ⁿ), so the axis top is a number to read.
int nice_ceiling(int v) {
  for (int p = 1;; p *= 10)
    for (int m : {1, 2, 5})
      if (m * p >= v) return m * p;
}
constexpr int kRow = 46, kListHead = 30;
}  // namespace

// -------------------------------------------------------------------- BarChart

BarChart::BarChart(const QString& name, QWidget* parent) : QWidget(parent) {
  setAccessibleName(name);
  setMinimumHeight(150);
  setMouseTracking(true);
}

void BarChart::set_bars(std::vector<Bar> bars) {
  bars_ = std::move(bars);
  hover_ = -1;
  update();
}

QRectF BarChart::plot() const { return QRectF(rect()).adjusted(30, 8, -2, -22); }

void BarChart::paintEvent(QPaintEvent*) {
  const Theme& t = theme();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  int peak = 0;
  for (auto& b : bars_) peak = std::max(peak, b.value);
  const int top = nice_ceiling(std::max(peak, 1));
  const QRectF area = plot();
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.82);
  p.setFont(small);
  for (int v : top >= 2 ? std::vector<int>{0, top / 2, top} : std::vector<int>{0, top}) {
    const qreal y = area.bottom() - area.height() * v / top;
    p.setPen(QPen(t.border, 1));
    p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    p.setPen(t.faint);
    p.drawText(QRectF(0, y - 8, area.left() - 8, 16), Qt::AlignRight | Qt::AlignVCenter, QString::number(v));
  }
  if (bars_.empty()) return;
  const qreal slot = area.width() / static_cast<qreal>(bars_.size());
  const qreal w = std::clamp(slot - 2.0, 1.0, 26.0);
  for (std::size_t i = 0; i < bars_.size(); ++i) {
    const qreal cx = area.left() + (static_cast<qreal>(i) + 0.5) * slot;
    if (bars_[i].value > 0) {
      const qreal h = std::max(2.0, area.height() * bars_[i].value / top);
      const qreal r = std::min({4.0, w / 2, h});
      const QRectF b(cx - w / 2, area.bottom() - h, w, h);
      QPainterPath shape;  // rounded at the data end only
      shape.moveTo(b.bottomLeft());
      shape.lineTo(b.left(), b.top() + r);
      shape.quadTo(b.topLeft(), QPointF(b.left() + r, b.top()));
      shape.lineTo(b.right() - r, b.top());
      shape.quadTo(b.topRight(), QPointF(b.right(), b.top() + r));
      shape.lineTo(b.bottomRight());
      shape.closeSubpath();
      p.fillPath(shape, static_cast<int>(i) == hover_ ? t.accent.lighter(118) : t.accent);
    }
    if (!bars_[i].label.isEmpty()) {
      p.setPen(t.faint);
      p.drawText(QRectF(cx - 40, area.bottom() + 5, 80, 16), Qt::AlignCenter, bars_[i].label);
    }
  }
}

// The whole column is the target, not just the painted bar.
void BarChart::mouseMoveEvent(QMouseEvent* e) {
  const QRectF area = plot();
  int i = -1;
  if (!bars_.empty() && e->position().x() >= area.left() && e->position().x() < area.right())
    i = static_cast<int>((e->position().x() - area.left()) / area.width() * static_cast<qreal>(bars_.size()));
  if (i == hover_) return;
  hover_ = i;
  update();
  if (i >= 0) QToolTip::showText(e->globalPosition().toPoint(), bars_[static_cast<std::size_t>(i)].tooltip, this);
  else QToolTip::hideText();
}

void BarChart::leaveEvent(QEvent*) {
  hover_ = -1;
  update();
}

// --------------------------------------------------------------------- TopList

TopList::TopList(CoverCache& covers, const QString& title, QWidget* parent) : QWidget(parent), covers_(covers), title_(title) {
  setAccessibleName(title);
  setMouseTracking(true);
  setMinimumWidth(230);
  setToolTip(tr("Double-click to play"));
  connect(&covers_, &CoverCache::loaded, this, [this] { update(); });
}

void TopList::set_rows(std::vector<db::ListeningStats::Top> rows) {
  rows_ = std::move(rows);
  hover_ = -1;
  setFixedHeight(kListHead + static_cast<int>(rows_.size()) * kRow);
  update();
}

int TopList::row_at(const QPoint& pos) const {
  const int r = (pos.y() - kListHead) / kRow;
  return pos.y() >= kListHead && r < static_cast<int>(rows_.size()) ? r : -1;
}

void TopList::paintEvent(QPaintEvent*) {
  const Theme& t = theme();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  QFont bold = font();
  bold.setWeight(QFont::DemiBold);
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.88);
  p.setFont(bold);
  p.setPen(t.text);
  p.drawText(QRect(0, 0, width(), 20), Qt::AlignLeft | Qt::AlignVCenter, title_);
  const int most = rows_.empty() ? 1 : std::max(1, rows_.front().plays);
  for (std::size_t i = 0; i < rows_.size(); ++i) {
    const auto& row = rows_[i];
    const QRect r(0, kListHead + static_cast<int>(i) * kRow, width(), kRow - 4);
    p.setPen(Qt::NoPen);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(r), 7, 7);
    p.save();
    p.setClipPath(clip);
    if (static_cast<int>(i) == hover_) p.fillRect(r, t.hover);
    p.fillRect(QRectF(r.left(), r.top(), r.width() * static_cast<qreal>(row.plays) / most, r.height()), t.accent_tint);
    p.restore();
    const QRect cover(r.left() + 5, r.top() + 4, 34, 34);
    bool loading = false;
    if (const QPixmap pm = covers_.request(row.art, 96, &loading); !pm.isNull()) p.drawPixmap(cover, pm);
    else p.fillRect(cover, t.raised);
    const QString count = QString::number(row.plays);
    const int count_w = QFontMetrics(bold).horizontalAdvance(count) + 14;
    const int x = cover.right() + 10, w = r.right() - count_w - x;
    const bool two = !row.detail.empty();
    p.setFont(bold);
    p.setPen(t.text);
    p.drawText(QRect(x, r.top() + (two ? 4 : 0), w, two ? 18 : r.height()), Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetrics(bold).elidedText(row.name.empty() ? tr("[Untitled]") : qs(row.name), Qt::ElideRight, w));
    p.drawText(QRect(r.right() - count_w, r.top(), count_w - 8, r.height()), Qt::AlignRight | Qt::AlignVCenter, count);
    if (two) {
      p.setFont(small);
      p.setPen(t.dim);
      p.drawText(QRect(x, r.top() + 21, w, 16), Qt::AlignLeft | Qt::AlignVCenter,
                 QFontMetrics(small).elidedText(qs(row.detail), Qt::ElideRight, w));
    }
  }
}

void TopList::mouseMoveEvent(QMouseEvent* e) {
  const int r = row_at(e->position().toPoint());
  if (r != hover_) {
    hover_ = r;
    update();
  }
}
void TopList::leaveEvent(QEvent*) {
  hover_ = -1;
  update();
}
void TopList::mouseDoubleClickEvent(QMouseEvent* e) {
  if (const int r = row_at(e->position().toPoint()); r >= 0) emit activated(r);
}

// ----------------------------------------------------------------- StatsDialog

StatsDialog::StatsDialog(db::Database& db, CoverCache& covers, QWidget* parent) : QDialog(parent), db_(db) {
  setWindowTitle(tr("Listening Stats"));
  setObjectName("stats_dialog");
  resize(900, 720);
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  auto* area = new QScrollArea(this);
  area->setWidgetResizable(true);
  area->setFrameShape(QFrame::NoFrame);
  auto* page = new QWidget(area);
  page->setObjectName("stats_page");
  page->setAttribute(Qt::WA_StyledBackground);
  area->setWidget(page);
  outer->addWidget(area);
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(26, 20, 26, 26);
  lay->setSpacing(14);

  auto* head = new QHBoxLayout;
  auto* title = new QLabel(tr("Your listening"), page);
  title->setObjectName("stats_title");
  head->addWidget(title);
  head->addStretch();
  period_ = new QButtonGroup(this);
  for (auto& [days, label] : {std::pair{7, tr("7 days")}, {30, tr("30 days")}, {365, tr("Year")}, {0, tr("All time")}}) {
    auto* b = new QPushButton(label, page);
    b->setProperty("segment", true);
    b->setCheckable(true);
    b->setAutoDefault(false);
    period_->addButton(b, days);
    head->addWidget(b);
  }
  lay->addLayout(head);

  auto* tiles = new QHBoxLayout;
  tiles->setSpacing(12);
  const QString captions[4] = {tr("Listening time"), tr("Plays"), tr("Artists"), tr("Day streak")};
  for (int i = 0; i < 4; ++i) {
    auto* box = new QWidget(page);
    box->setObjectName("stat_tile");
    box->setAttribute(Qt::WA_StyledBackground);
    auto* bl = new QVBoxLayout(box);
    bl->setContentsMargins(16, 12, 16, 12);
    bl->setSpacing(1);
    auto* caption = new QLabel(captions[i], box);
    caption->setObjectName("np_album");
    tiles_[i] = new QLabel(box);
    tiles_[i]->setObjectName("stat_value");
    tile_notes_[i] = new QLabel(box);
    tile_notes_[i]->setObjectName("tp_artist");
    bl->addWidget(caption);
    bl->addWidget(tiles_[i]);
    bl->addWidget(tile_notes_[i]);
    tiles->addWidget(box, 1);
  }
  lay->addLayout(tiles);

  empty_ = new QLabel(tr("Nothing played in this period yet. A song counts once half of it has been heard."), page);
  empty_->setObjectName("empty_hint");
  empty_->setWordWrap(true);
  lay->addWidget(empty_);

  auto heading = [&](const QString& text) {
    auto* l = new QLabel(text, page);
    l->setObjectName("stats_heading");
    return l;
  };
  auto* charts = new QGridLayout;
  charts->setHorizontalSpacing(28);
  days_title_ = heading({});
  days_ = new BarChart(tr("Plays over time"), page);
  hours_ = new BarChart(tr("Plays by hour of the day"), page);
  charts->addWidget(days_title_, 0, 0);
  charts->addWidget(heading(tr("Plays by hour of the day")), 0, 1);
  charts->addWidget(days_, 1, 0);
  charts->addWidget(hours_, 1, 1);
  charts->setColumnStretch(0, 3);
  charts->setColumnStretch(1, 2);
  lay->addLayout(charts);
  lay->addSpacing(8);

  songs_ = new TopList(covers, tr("Top songs"), page);
  artists_ = new TopList(covers, tr("Top artists"), page);
  albums_ = new TopList(covers, tr("Top albums"), page);
  auto* lists = new QHBoxLayout;
  lists->setSpacing(20);
  for (auto* l : {songs_, artists_, albums_}) lists->addWidget(l, 1, Qt::AlignTop);
  lay->addLayout(lists);
  lay->addStretch(1);

  connect(songs_, &TopList::activated, this, [this](int r) { emit play_requested(Kind::Song, stats_.top_songs[static_cast<std::size_t>(r)]); });
  connect(artists_, &TopList::activated, this, [this](int r) { emit play_requested(Kind::Artist, stats_.top_artists[static_cast<std::size_t>(r)]); });
  connect(albums_, &TopList::activated, this, [this](int r) { emit play_requested(Kind::Album, stats_.top_albums[static_cast<std::size_t>(r)]); });
  connect(period_, &QButtonGroup::idClicked, this, &StatsDialog::load);
  period_->button(30)->setChecked(true);
  load(30);
}

void StatsDialog::load(int days) {
  const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  // Whole local days, today included.
  const QDate today = QDate::currentDate(), first = days ? today.addDays(1 - days) : QDate();
  const Timestamp from = days ? Timestamp{std::chrono::seconds{first.startOfDay().toSecsSinceEpoch()}} : Timestamp{};
  auto s = db::listening_stats(db_, from, now + std::chrono::seconds{1});
  stats_ = s ? std::move(*s) : db::ListeningStats{};
  const QLocale locale;

  tiles_[0]->setText(listening_time(stats_.time));
  const int active = static_cast<int>(stats_.days.size());
  tile_notes_[0]->setText(active ? tr("%1 a day when listening").arg(listening_time(stats_.time / active)) : QString());
  tiles_[1]->setText(locale.toString(stats_.plays));
  tile_notes_[1]->setText(stats_.songs == 1 ? tr("1 song") : tr("%1 different songs").arg(locale.toString(stats_.songs)));
  tiles_[2]->setText(locale.toString(stats_.artists));
  tile_notes_[2]->setText(stats_.first_plays == 1 ? tr("1 song heard for the first time") : tr("%1 songs heard for the first time").arg(locale.toString(stats_.first_plays)));
  tiles_[3]->setText(locale.toString(stats_.streak_days));
  tile_notes_[3]->setText(stats_.streak_days ? (stats_.streak_days == 1 ? tr("day in a row") : tr("days in a row")) : tr("Play something today"));
  if (stats_.undated > 0) tile_notes_[0]->clear();  // the days are only partly known
  empty_->setText(stats_.plays == 0 ? tr("Nothing played in this period yet. A song counts once half of it has been heard.")
                                    : tr("%1 of these plays are from before BeatHive kept dates. They count in the totals and top lists, "
                                         "but can't be placed in the charts.").arg(locale.toString(stats_.undated)));
  empty_->setVisible(stats_.plays == 0 || stats_.undated > 0);

  // Days for a month or less, months for anything longer.
  const bool monthly = days == 0 || days > 60;
  days_title_->setText(monthly ? tr("Plays per month") : tr("Plays per day"));
  QMap<QDate, int> plays;
  QMap<QDate, qint64> time;
  for (auto& d : stats_.days) {
    QDate date = QDate::fromString(qs(d.date), Qt::ISODate);
    if (monthly) date = QDate(date.year(), date.month(), 1);
    plays[date] += d.plays;
    time[date] += d.time.count();
  }
  std::vector<BarChart::Bar> bars;
  QDate at = days ? first : (plays.isEmpty() ? today : plays.firstKey());
  if (monthly) at = QDate(at.year(), at.month(), 1);
  const auto total = monthly ? (today.year() - at.year()) * 12 + today.month() - at.month() + 1 : at.daysTo(today) + 1;
  const auto every = std::max<qint64>(1, (total + 6) / 7);  // about seven labels, however long the period
  for (qint64 i = 0; at <= today; ++i, at = monthly ? at.addMonths(1) : at.addDays(1)) {
    const QString name = monthly ? locale.toString(at, "MMMM yyyy") : locale.toString(at, "dddd, d MMMM");
    const QString label = i % every ? QString() : monthly ? locale.toString(at, total > 14 ? "MMM yy" : "MMM") : locale.toString(at, days <= 7 ? "ddd" : "d MMM");
    bars.push_back({plays.value(at), label, QString("%1\n%2 · %3").arg(name, plays_text(plays.value(at)), listening_time(std::chrono::milliseconds{time.value(at)}))});
  }
  days_->set_bars(std::move(bars));

  std::vector<BarChart::Bar> hours;
  for (int h = 0; h < 24; ++h) {
    const int n = stats_.by_hour[static_cast<std::size_t>(h)];
    hours.push_back({n, h % 6 ? QString() : locale.toString(QTime(h, 0), QLocale::ShortFormat),
                     QString("%1 – %2\n%3").arg(locale.toString(QTime(h, 0), QLocale::ShortFormat), locale.toString(QTime((h + 1) % 24, 0), QLocale::ShortFormat), plays_text(n))});
  }
  hours_->set_bars(std::move(hours));
  songs_->set_rows(stats_.top_songs);
  artists_->set_rows(stats_.top_artists);
  albums_->set_rows(stats_.top_albums);
}

}  // namespace bh::ui
