#include "ui/home_view.hpp"

#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTime>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

#include "ui/controls.hpp"
#include "ui/theme.hpp"

namespace bh::ui {

namespace {
constexpr int kGap = 18, kHeader = 38, kText = 46, kCover = 160, kCardW = 250, kCardH = 128, kRadius = 8;

// Draws `pm` cropped to fill `target`.
void draw_filled(QPainter& p, const QRectF& target, const QPixmap& pm) {
  const QSizeF s(pm.size());
  const qreal scale = std::max(target.width() / s.width(), target.height() / s.height());
  const QSizeF part(target.width() / scale, target.height() / scale);
  p.drawPixmap(target, pm, QRectF(QPointF((s.width() - part.width()) / 2, (s.height() - part.height()) / 2), part));
}
}  // namespace

// ----------------------------------------------------------------------- Shelf

Shelf::Shelf(CoverCache& covers, const QString& title, Look look, QWidget* parent)
    : QWidget(parent), covers_(covers), look_(look) {
  setMouseTracking(true);
  setFocusPolicy(Qt::TabFocus);
  setAccessibleName(title);
  setFixedHeight(kHeader + cover_h() + (look == Look::Covers ? kText : 0) + 4);
  title_ = new QLabel(title, this);
  title_->setObjectName("shelf_title");
  back_ = new IconButton(Glyph::Back, 28, 16, this);
  forward_ = new IconButton(Glyph::Forward, 28, 16, this);
  back_->setToolTip(tr("Scroll back"));
  forward_->setToolTip(tr("Scroll on"));
  const int step = tile_w() + kGap;
  auto page = [this, step] { return std::max(1, (width() + kGap) / step) * step; };
  connect(back_, &QAbstractButton::clicked, this, [this, page] { scroll_to(offset_ - page(), true); });
  connect(forward_, &QAbstractButton::clicked, this, [this, page] { scroll_to(offset_ + page(), true); });
  glide_.setDuration(260);
  glide_.setEasingCurve(QEasingCurve::OutCubic);
  connect(&glide_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { scroll_to(v.toInt(), false); });
  connect(&covers_, &CoverCache::loaded, this, [this] { update(); });
}

int Shelf::tile_w() const { return look_ == Look::Cards ? kCardW : kCover; }
int Shelf::cover_h() const { return look_ == Look::Cards ? kCardH : kCover; }
int Shelf::max_offset() const { return std::max(0, count() * (tile_w() + kGap) - kGap - width()); }
QRect Shelf::tile_rect(int i) const {
  return {i * (tile_w() + kGap) - offset_, kHeader, tile_w(), cover_h() + (look_ == Look::Covers ? kText : 0)};
}
QRect Shelf::play_rect(int i) const {
  const QRect r = tile_rect(i);
  return {r.right() - 48, r.top() + cover_h() - 48, 40, 40};
}

int Shelf::index_at(const QPoint& pos) const {
  for (int i = 0; i < count(); ++i)
    if (tile_rect(i).contains(pos)) return i;
  return -1;
}

void Shelf::set_items(std::vector<TileItem> items) {
  items_ = std::move(items);
  hover_ = -1;
  current_ = std::clamp(current_, 0, std::max(0, count() - 1));
  scroll_to(offset_, false);
}

void Shelf::scroll_to(int offset, bool animated) {
  offset = std::clamp(offset, 0, max_offset());
  if (animated && offset != offset_) {
    glide_.stop();
    glide_.setStartValue(offset_);
    glide_.setEndValue(offset);
    glide_.start();
    return;
  }
  offset_ = offset;
  update_arrows();
  update();
}

void Shelf::update_arrows() {
  const bool any = max_offset() > 0;
  back_->setVisible(any);
  forward_->setVisible(any);
  back_->setEnabled(offset_ > 0);
  forward_->setEnabled(offset_ < max_offset());
}

void Shelf::resizeEvent(QResizeEvent*) {
  title_->setGeometry(0, 0, std::max(0, width() - 70), kHeader - 8);
  forward_->move(width() - 28, 0);
  back_->move(width() - 58, 0);
  scroll_to(offset_, false);
}

void Shelf::paint_tile(QPainter& p, int i) {
  const Theme& t = theme();
  const TileItem& item = items_[static_cast<std::size_t>(i)];
  const QRect cell = tile_rect(i);
  const QRectF art(cell.left(), cell.top(), tile_w(), cover_h());
  QPainterPath clip;
  clip.addRoundedRect(art, kRadius, kRadius);
  p.fillPath(clip, t.raised);
  p.save();
  p.setClipPath(clip);
  bool loading = false;
  auto cover = [&](ArtId id, qreal side) {
    const int want = static_cast<int>(std::ceil(side * devicePixelRatioF()));
    return covers_.request(id, want <= 192 ? 192 : want <= 256 ? 256 : want <= 384 ? 384 : 512, &loading);
  };
  if (look_ == Look::Cards && item.mosaic.size() >= 3) {
    // Three covers side by side, under a shade the text can sit on.
    const qreal w = art.width() / 3;
    for (int k = 0; k < 3; ++k)
      if (const QPixmap pm = cover(item.mosaic[static_cast<std::size_t>(k)], art.height()); !pm.isNull())
        draw_filled(p, QRectF(art.left() + k * w, art.top(), w + 0.5, art.height()), pm);
  } else if (const QPixmap pm = cover(item.art, art.width()); !pm.isNull()) {
    draw_filled(p, art, pm);
  } else if (!loading) {
    const qreal side = art.height() * 0.36;
    paint_glyph(p, Glyph::Note, QRectF(art.center() - QPointF(side / 2, side / 2), QSizeF(side, side)), t.faint);
  }
  if (look_ == Look::Cards) {
    QLinearGradient shade(art.topLeft(), art.bottomLeft());
    shade.setColorAt(0, QColor(0, 0, 0, 70));
    shade.setColorAt(1, QColor(0, 0, 0, 215));
    p.fillRect(art, shade);
  }
  if (i == hover_) p.fillRect(art, QColor(255, 255, 255, 18));
  p.restore();

  if (hasFocus() && i == current_) {
    p.setPen(QPen(t.accent, 2));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(art.adjusted(1, 1, -1, -1), kRadius, kRadius);
  }
  const bool cards = look_ == Look::Cards;
  QFont title = font();
  title.setWeight(QFont::DemiBold);
  if (cards) title.setPointSizeF(title.pointSizeF() * 1.12);
  QFont sub = font();
  sub.setPointSizeF(sub.pointSizeF() * 0.9);
  const int x = cards ? cell.left() + 14 : cell.left();
  const int w = cards ? tile_w() - 28 - (i == hover_ ? 44 : 0) : tile_w();
  const int y = cards ? cell.top() + kCardH - 50 : cell.top() + kCover + 7;
  p.setFont(title);
  p.setPen(cards ? QColor(Qt::white) : t.text);
  p.drawText(QRect(x, y, w, 20), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(title).elidedText(item.title, Qt::ElideRight, w));
  p.setFont(sub);
  p.setPen(cards ? QColor(255, 255, 255, 190) : t.dim);
  p.drawText(QRect(x, y + 20, w, 17), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(sub).elidedText(item.subtitle, Qt::ElideRight, w));

  if (i == hover_) {
    const QRectF b(play_rect(i));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 70));
    p.drawEllipse(b.translated(0, 2));
    p.setBrush(over_play_ ? t.accent.lighter(112) : t.accent);
    p.drawEllipse(b);
    paint_glyph(p, Glyph::Play, b.adjusted(10, 10, -10, -10), t.accent_text);
  }
}

void Shelf::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  for (int i = 0; i < count(); ++i)
    if (const QRect r = tile_rect(i); r.right() >= 0 && r.left() < width()) paint_tile(p, i);
}

void Shelf::set_hover(const QPoint& pos) {
  const int i = index_at(pos);
  const bool play = i >= 0 && play_rect(i).contains(pos);
  if (i != hover_ || play != over_play_) {
    hover_ = i;
    over_play_ = play;
    setToolTip(i < 0 ? QString() : items_[static_cast<std::size_t>(i)].title);
    update();
  }
  setCursor(i >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void Shelf::mouseMoveEvent(QMouseEvent* e) { set_hover(e->position().toPoint()); }
void Shelf::leaveEvent(QEvent*) { set_hover({-1, -1}); }

void Shelf::mousePressEvent(QMouseEvent* e) {
  const QPoint pos = e->position().toPoint();
  const int i = index_at(pos);
  if (i < 0 || e->button() != Qt::LeftButton) return QWidget::mousePressEvent(e);
  current_ = i;
  if (play_rect(i).contains(pos)) emit play_requested(i);
  else emit activated(i);
}

void Shelf::contextMenuEvent(QContextMenuEvent* e) {
  if (const int i = index_at(e->pos()); i >= 0) emit context_requested(i, e->globalPos());
}

// Sideways (a trackpad swipe, a tilting wheel, or Shift + wheel) scrolls the shelf; up and down
// stays with the page.
void Shelf::wheelEvent(QWheelEvent* e) {
  const QPoint d = e->pixelDelta().isNull() ? e->angleDelta() : e->pixelDelta();
  const int dx = d.x() != 0 ? d.x() : (e->modifiers() & Qt::ShiftModifier) ? d.y() : 0;
  if (dx == 0 || std::abs(d.y()) > std::abs(dx) || max_offset() == 0) return e->ignore();
  glide_.stop();
  scroll_to(offset_ - dx, false);
  e->accept();
}

void Shelf::keyPressEvent(QKeyEvent* e) {
  if (count() == 0) return QWidget::keyPressEvent(e);
  switch (e->key()) {
    case Qt::Key_Left: current_ = std::max(0, current_ - 1); break;
    case Qt::Key_Right: current_ = std::min(count() - 1, current_ + 1); break;
    case Qt::Key_Return:
    case Qt::Key_Enter: emit activated(current_); return;
    case Qt::Key_Space: emit play_requested(current_); return;
    default: return QWidget::keyPressEvent(e);
  }
  const QRect r = tile_rect(current_);
  if (r.left() < 0) scroll_to(offset_ + r.left(), true);
  else if (r.right() > width()) scroll_to(offset_ + r.right() - width() + 1, true);
  update();
}

// -------------------------------------------------------------------- HomeView

HomeView::HomeView(CoverCache& covers, QWidget* parent) : QScrollArea(parent) {
  setObjectName("home_view");
  setFrameShape(QFrame::NoFrame);
  setWidgetResizable(true);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto* page = new QWidget(this);
  page->setObjectName("home_page");
  page->setAttribute(Qt::WA_StyledBackground);
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(28, 22, 28, 28);
  lay->setSpacing(22);

  greeting_ = new ElidedLabel(page);
  greeting_->setObjectName("home_greeting");
  summary_ = new ElidedLabel(page);
  summary_->setObjectName("home_summary");
  auto* stats = new QPushButton(tr("Listening Stats"), page);
  auto* shuffle = new QPushButton(tr("Shuffle All"), page);
  shuffle->setObjectName("home_shuffle");
  shuffle->setProperty("accent", true);
  for (auto* b : {stats, shuffle}) b->setCursor(Qt::PointingHandCursor);
  auto* names = new QVBoxLayout;
  names->setSpacing(3);
  names->addWidget(greeting_);
  names->addWidget(summary_);
  auto* head = new QHBoxLayout;
  head->setSpacing(10);
  head->addLayout(names, 1);
  head->addWidget(stats, 0, Qt::AlignVCenter);
  head->addWidget(shuffle, 0, Qt::AlignVCenter);
  lay->addLayout(head);

  const QString titles[RowCount] = {tr("Mixes for you"),         tr("Jump back in"),         tr("On repeat this month"),
                                    tr("New in your library"),   tr("Forgotten favourites"), tr("Something different")};
  for (int r = 0; r < RowCount; ++r) {
    auto* s = shelves_[r] = new Shelf(covers, titles[r], r == Mixes ? Shelf::Look::Cards : Shelf::Look::Covers, page);
    s->setObjectName(QString("shelf_%1").arg(r));
    s->hide();
    lay->addWidget(s);
    connect(s, &Shelf::activated, this, [this, r](int i) { emit activated(r, i); });
    connect(s, &Shelf::play_requested, this, [this, r](int i) { emit play_requested(r, i); });
    connect(s, &Shelf::context_requested, this, [this, r](int i, const QPoint& g) { emit context_requested(r, i, g); });
  }
  lay->addStretch(1);
  setWidget(page);
  connect(shuffle, &QPushButton::clicked, this, &HomeView::shuffle_all_requested);
  connect(stats, &QPushButton::clicked, this, &HomeView::stats_requested);
  greet();
}

void HomeView::greet() {
  const int h = QTime::currentTime().hour();
  greeting_->setText(h < 5 ? tr("Late night listening") : h < 12 ? tr("Good morning") : h < 18 ? tr("Good afternoon") : tr("Good evening"));
}

void HomeView::showEvent(QShowEvent* e) {
  greet();
  QScrollArea::showEvent(e);
}

void HomeView::set_summary(const QString& text) { summary_->setText(text); }

void HomeView::set_row(Row row, std::vector<TileItem> items) {
  shelves_[row]->setVisible(!items.empty());
  shelves_[row]->set_items(std::move(items));
}

}  // namespace bh::ui
