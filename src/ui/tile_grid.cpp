#include "ui/tile_grid.hpp"

#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QLabel>
#include <QPainter>
#include <cmath>
#include <QPushButton>
#include <QScrollBar>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>

#include "core/util/text.hpp"
#include "ui/glyphs.hpp"
#include "ui/item_roles.hpp"
#include "ui/qt_util.hpp"
#include "ui/theme.hpp"
#include "ui/track_delegate.hpp"

namespace bh::ui {

namespace {
constexpr int kPad = 10;
constexpr int kTextHeight = 40;
constexpr int kMargin = 12;
constexpr int kPanelGap = 10;         // space above and below the open panel (the caret lives in the top one)
constexpr int kDetailHeader = 70;
constexpr std::size_t kMaxVisibleRows = 10;
constexpr int kCompactGap = 4;
}  // namespace

TileItem album_item(const AlbumSummary& a) {
  QString artist = a.key.album_artist.empty() ? QObject::tr("Unknown Artist") : qs(a.key.album_artist);
  if (a.year) artist += QString(" · %1").arg(*a.year);
  return {a.key.album.empty() ? QObject::tr("[Unknown Album]") : qs(a.key.album), artist,
          qs(a.key.album_artist) + '\x1f' + qs(a.key.album), a.art, {}};
}

QString track_meta(const QString& lead, const std::vector<const Track*>& tracks) {
  std::chrono::milliseconds total{0};
  for (const Track* t : tracks) total += t->audio.duration;
  const auto minutes = std::chrono::duration_cast<std::chrono::minutes>(total).count();
  return QString("%1 · %2 · %3")
      .arg(lead, tracks.size() == 1 ? QObject::tr("1 track") : QObject::tr("%1 tracks").arg(tracks.size()),
           minutes >= 60 ? QObject::tr("%1 h %2 min").arg(minutes / 60).arg(minutes % 60) : QObject::tr("%1 min").arg(minutes));
}

// ------------------------------------------------------------------ TileDetail

TileDetail::TileDetail(QWidget* parent) : QWidget(parent) {
  setObjectName("album_detail");
  setAttribute(Qt::WA_StyledBackground);

  title_ = new QLabel(this);
  title_->setObjectName("np_title");
  meta_ = new QLabel(this);
  meta_->setObjectName("np_album");
  play_ = new IconButton(Glyph::Play, 38, 18, this);
  play_->set_look(IconButton::Look::Round);
  play_->setCursor(Qt::PointingHandCursor);

  table_ = new QTableWidget(0, 4, this);
  table_->setObjectName("album_tracks");
  auto* delegate = new TrackDelegate(table_);
  table_->setItemDelegate(delegate);
  connect(delegate, &TrackDelegate::rating_clicked, this, [this](const QModelIndex& i, int stars) {
    if (auto* it = table_->item(i.row(), i.column())) it->setData(RatingRole, stars);
    emit rating_requested(ids_[static_cast<std::size_t>(i.row())], stars);
  });
  connect(delegate, &TrackDelegate::loved_clicked, this, [this](const QModelIndex& i, bool loved) {
    if (auto* it = table_->item(i.row(), i.column())) it->setData(LovedRole, loved);
    emit loved_requested(ids_[static_cast<std::size_t>(i.row())], loved);
  });
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setShowGrid(false);
  table_->setFrameShape(QFrame::NoFrame);
  table_->setMouseTracking(true);
  table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  table_->horizontalHeader()->hide();
  table_->verticalHeader()->hide();
  table_->verticalHeader()->setDefaultSectionSize(kRowHeight);
  table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
  table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
  table_->setColumnWidth(0, 52);
  table_->setColumnWidth(2, TrackDelegate::kRatingWidth);
  table_->setColumnWidth(3, 76);
  // A scroll area's minimum size hint is taller than one or two rows; left alone, the layout
  // squeezes the header to make room and the first track overlaps the album details.
  table_->setMinimumHeight(kRowHeight);
  table_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);

  auto* names = new QVBoxLayout;
  names->setSpacing(2);
  names->addStretch();
  names->addWidget(title_);
  names->addWidget(meta_);
  names->addStretch();
  auto* head = new QHBoxLayout;
  head->setContentsMargins(20, 0, 20, 0);
  head->addLayout(names, 1);
  head->addWidget(play_, 0, Qt::AlignVCenter);
  connect(play_, &QAbstractButton::clicked, this, [this] { emit play_requested(album_current_ ? -1 : 0); });

  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(0);
  auto* header = new QWidget(this);
  header->setFixedHeight(kDetailHeader);
  header->setLayout(head);
  lay->addWidget(header);
  lay->addWidget(table_, 1);

  // Double-clicks are read straight off the viewport rather than through cellDoubleClicked, which
  // Qt drops whenever the press and the double-click don't land on the very same (still valid)
  // index; a click in the stars column is a rating, not "play".
  table_->viewport()->installEventFilter(this);
  table_->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(table_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    const QModelIndex index = table_->indexAt(pos);
    if (!index.isValid()) return;
    table_->selectRow(index.row());
    emit context_requested(index.row(), table_->viewport()->mapToGlobal(pos));
  });
}

bool TileDetail::eventFilter(QObject* watched, QEvent* e) {
  if (watched == table_->viewport() && e->type() == QEvent::MouseButtonDblClick) {
    auto* me = static_cast<QMouseEvent*>(e);
    const QModelIndex index = table_->indexAt(me->position().toPoint());
    if (me->button() == Qt::LeftButton && index.isValid() && index.column() != 2) {
      emit play_requested(index.row());
      return true;
    }
  }
  return QWidget::eventFilter(watched, e);
}

int TileDetail::height_for(std::size_t tracks) {
  return kDetailHeader + static_cast<int>(std::clamp<std::size_t>(tracks, 1, kMaxVisibleRows)) * kRowHeight + 8;
}

void TileDetail::show_detail(const DetailData& info) {
  const auto& tracks = info.tracks;
  ids_.clear();
  for (const Track* t : tracks) ids_.push_back(t->id);
  title_->setText(info.title);
  meta_->setText(info.meta);

  table_->setRowCount(static_cast<int>(tracks.size()));
  auto put = [&](int row, int col, const QString& text, CellKind kind, Qt::Alignment align) {
    auto* it = new QTableWidgetItem(text);
    it->setData(KindRole, static_cast<int>(kind));
    it->setData(Qt::TextAlignmentRole, static_cast<int>(align));
    table_->setItem(row, col, it);
  };
  for (int r = 0; r < static_cast<int>(tracks.size()); ++r) {
    const Track& t = *tracks[static_cast<std::size_t>(r)];
    const QString number = t.tags.track_no ? QString::number(*t.tags.track_no) : QString::number(r + 1);
    put(r, 0, number, CellKind::Numeric, Qt::AlignRight | Qt::AlignVCenter);
    put(r, 1, t.tags.title.empty() ? from_path(t.file.path.stem()) : qs(t.tags.title), CellKind::Primary,
        Qt::AlignLeft | Qt::AlignVCenter);
    put(r, 2, QString(), CellKind::Rating, Qt::AlignLeft | Qt::AlignVCenter);
    table_->item(r, 2)->setData(RatingRole, static_cast<int>(t.lib.rating.stars));
    table_->item(r, 2)->setData(LovedRole, t.lib.loved);
    put(r, 3, qs(text::format_duration(t.audio.duration)), CellKind::Numeric, Qt::AlignRight | Qt::AlignVCenter);
  }
  table_->scrollToTop();
}

void TileDetail::set_playback(TrackId id, playback::PlayState state) {
  album_current_ = id && std::find(ids_.begin(), ids_.end(), id) != ids_.end();
  const bool playing = album_current_ && state == playback::PlayState::Playing;
  play_->set_glyph(playing ? Glyph::Pause : Glyph::Play);
  play_->setToolTip(playing ? tr("Pause album") : album_current_ ? tr("Resume album") : tr("Play album"));
}

// ---------------------------------------------------------------------- TileGrid

TileGrid::TileGrid(CoverCache& covers, DetailOf detail_of, QWidget* parent)
    : QAbstractScrollArea(parent), covers_(covers), detail_of_(std::move(detail_of)) {
  setObjectName("album_grid");
  setFrameShape(QFrame::NoFrame);
  setFocusPolicy(Qt::StrongFocus);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  viewport()->setMouseTracking(true);
  viewport()->setAutoFillBackground(false);
  verticalScrollBar()->setSingleStep(48);
  settle_.setSingleShot(true);
  settle_.setInterval(150);
  connect(&settle_, &QTimer::timeout, this, [this] {
    resizing_ = false;
    viewport()->update();
  });
  connect(&covers_, &CoverCache::loaded, this, [this] { viewport()->update(); });

  detail_ = new TileDetail(viewport());
  detail_->hide();
  connect(detail_, &TileDetail::rating_requested, this, &TileGrid::rating_requested);
  connect(detail_, &TileDetail::context_requested, this, [this](int row, const QPoint& global) {
    if (expanded_ >= 0) emit track_context_requested(expanded_, row, global);
  });
  connect(detail_, &TileDetail::loved_requested, this, &TileGrid::loved_requested);
  connect(detail_, &TileDetail::play_requested, this, [this](int row) {
    // row -1 is the album's play button while the album is playing: pause / resume. A track row
    // always starts that track, even when it belongs to the album that is playing.
    if (expanded_ >= 0) emit play_requested(expanded_, std::max(row, 0), row < 0);
  });
}

void TileGrid::set_playback(TrackId id, playback::PlayState state) {
  playing_track_ = id;
  playback_state_ = state;
  detail_->set_playback(id, state);
}

int TileGrid::pad() const { return compact_ ? kCompactGap / 2 : kPad; }
int TileGrid::margin() const { return compact_ ? kCompactGap : kMargin; }
int TileGrid::cell_w() const { return cover_px_ + 2 * pad(); }
int TileGrid::cell_h() const { return cover_px_ + (titles_ ? kTextHeight : 0) + 2 * pad(); }

int TileGrid::columns() const {
  if (compact_) return compact_columns_;
  return std::max(1, (viewport()->width() + 2 * pad()) / cell_w());
}

void TileGrid::set_compact(bool on) {
  if (compact_ == on) return;
  compact_ = on;
  relayout();
  if (expanded_ >= 0) reveal_panel();
}

void TileGrid::set_cover_size(int px) {
  px = std::clamp(px, kMinCoverSize, kMaxCoverSize);
  if (base_cover_ == px) return;
  base_cover_ = px;
  relayout();
  if (expanded_ >= 0) reveal_panel();
}

void TileGrid::set_titles_visible(bool on) {
  if (titles_ == on) return;
  titles_ = on;
  relayout();
  if (expanded_ >= 0) reveal_panel();
}

// Compact covers fill the width exactly: as many columns as fit at about the chosen size, then
// every cover grows to share out the slack.
void TileGrid::update_metrics() {
  if (!compact_) {
    cover_px_ = base_cover_;
    return;
  }
  const int avail = std::max(1, viewport()->width() - 2 * kCompactGap);
  compact_columns_ = std::max(1, (avail + kCompactGap) / (base_cover_ + kCompactGap));
  cover_px_ = std::max(40, (avail - (compact_columns_ - 1) * kCompactGap) / compact_columns_);
}
int TileGrid::grid_left() const {
  const int artwork_width = columns() * cover_px_ + (columns() - 1) * (cell_w() - cover_px_);
  return std::max(0, (viewport()->width() - artwork_width) / 2);
}
int TileGrid::row_count() const { return (count() + columns() - 1) / columns(); }
int TileGrid::panel_height() const { return expanded_ >= 0 ? detail_->height() + 2 * kPanelGap : 0; }

int TileGrid::row_top(int row) const {
  int y = margin() + row * cell_h();
  if (expanded_ >= 0 && row > expanded_ / columns()) y += panel_height();
  return y;
}

int TileGrid::panel_top() const { return margin() + (expanded_ / columns() + 1) * cell_h(); }
int TileGrid::content_height() const { return 2 * margin() + row_count() * cell_h() + panel_height(); }

QRect TileGrid::tile_rect(int index) const {
  const int cols = columns();
  return {grid_left() + (index % cols) * cell_w() - pad(), row_top(index / cols), cell_w(), cell_h()};
}

int TileGrid::index_at(const QPoint& pos) const {
  const int y = pos.y() + verticalScrollBar()->value();
  for (int row = 0, rows = row_count(); row < rows; ++row) {
    const int top = row_top(row);
    if (y < top || y >= top + cell_h()) continue;
    const int col = (pos.x() - (grid_left() - pad())) / cell_w();
    const int i = row * columns() + col;
    return pos.x() >= grid_left() - pad() && col < columns() && i < count() ? i : -1;
  }
  return -1;
}

void TileGrid::relayout() {
  update_metrics();
  if (expanded_ >= 0) {
    detail_->setFixedSize(std::max(200, viewport()->width() - 2 * margin()), detail_->height());
    detail_->move(margin(), panel_top() + kPanelGap - verticalScrollBar()->value());
  }
  auto* bar = verticalScrollBar();
  bar->setPageStep(viewport()->height());
  bar->setRange(0, std::max(0, content_height() - viewport()->height()));
  if (expanded_ >= 0) detail_->move(margin(), panel_top() + kPanelGap - bar->value());
  viewport()->update();
}

void TileGrid::set_items(std::vector<TileItem> items) {
  QString open;
  if (expanded_ >= 0) open = items_[static_cast<std::size_t>(expanded_)].key;
  const bool was_open = expanded_ >= 0;
  items_ = std::move(items);
  hover_ = current_ = -1;
  expanded_ = -1;
  detail_->hide();
  if (was_open)
    for (int i = 0; i < count(); ++i)
      if (items_[static_cast<std::size_t>(i)].key == open) {
        set_expanded(i);
        current_ = i;
        break;
      }
  relayout();
}

void TileGrid::set_expanded(int index) {
  if (index < 0 || index >= count()) {
    expanded_ = -1;
    detail_->hide();
    relayout();
    return;
  }
  const DetailData info = detail_of_(index);
  detail_->show_detail(info);
  detail_->set_playback(playing_track_, playback_state_);
  detail_->setFixedHeight(TileDetail::height_for(info.tracks.size()));
  expanded_ = index;
  detail_->show();
  relayout();
  reveal_panel();
}

// Scrolls just enough that the open panel (and its row of covers, if both fit) is on screen.
// When they don't, the tracks win, with a strip of the album's title left in view above them.
void TileGrid::reveal_panel() {
  auto* bar = verticalScrollBar();
  const int top = row_top(expanded_ / columns());
  const int bottom = panel_top() + panel_height();
  int v = bar->value();
  if (bottom > v + viewport()->height()) v = bottom - viewport()->height();
  if (bottom - top > viewport()->height()) v = std::min(bottom - viewport()->height(), panel_top() - 48);
  else if (top < v) v = top - 6;
  bar->setValue(std::clamp(v, bar->minimum(), bar->maximum()));
}

void TileGrid::paint_tile(QPainter& p, int index) {
  const Theme& t = theme();
  const QRect cell = tile_rect(index);
  const TileItem& item = items_[static_cast<std::size_t>(index)];
  const bool open = index == expanded_;

  const bool roomy = !compact_ && titles_;  // a highlight around the whole cell, text and all
  if (roomy && (open || index == hover_)) {
    p.setPen(Qt::NoPen);
    p.setBrush(open ? t.accent_tint : t.hover);
    p.drawRoundedRect(cell.adjusted(2, 2, -2, -2), 8, 8);
  }
  if (roomy && hasFocus() && index == current_ && !open) {
    p.setPen(QPen(t.faint, 1));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(cell.adjusted(2, 2, -2, -2), 8, 8);
  }

  const QRect cover(cell.left() + pad(), cell.top() + pad(), cover_px_, cover_px_);
  p.fillRect(cover, t.raised);
  // Smooth scaling is costly per frame; while the grid is being resized, draw fast and repaint
  // smoothly once it settles.
  p.setRenderHint(QPainter::SmoothPixmapTransform, !resizing_);
  bool loading = false;
  const QPixmap pm = item.mosaic.size() >= 4 ? QPixmap() : cover_pixmap(item.art, cover_px_, &loading);
  if (item.mosaic.size() >= 4) {
    const int half = cover_px_ / 2;
    for (int k = 0; k < 4; ++k) {
      const QRect cell_rect(cover.left() + (k % 2) * half, cover.top() + (k / 2) * half, half, half);
      bool part_loading = false;
      const QPixmap part = cover_pixmap(item.mosaic[static_cast<std::size_t>(k)], half, &part_loading);
      if (part.isNull()) continue;
      // Crop to a square so every quarter is filled edge to edge.
      const QSizeF s = QSizeF(part.size());
      const qreal side = std::min(s.width(), s.height());
      p.drawPixmap(QRectF(cell_rect), part, QRectF((s.width() - side) / 2, (s.height() - side) / 2, side, side));
    }
  } else if (pm.isNull()) {
    // Still loading: just the empty tile, so a note glyph doesn't flash up and then vanish.
    if (!loading) {
      const int inset = cover_px_ * 3 / 10;
      paint_glyph(p, Glyph::Note, QRectF(cover).adjusted(inset, inset, -inset, -inset), t.faint);
    }
  } else {
    // Fitted into the square (the pixmap comes in a size bucket); non-square art is centred.
    const qreal scale = static_cast<qreal>(cover_px_) / std::max(pm.width(), pm.height());
    const QSizeF fitted = QSizeF(pm.size()) * scale;
    p.drawPixmap(QRectF(cover.left() + (cover_px_ - fitted.width()) / 2, cover.top() + (cover_px_ - fitted.height()) / 2,
                        fitted.width(), fitted.height()),
                 pm, QRectF(pm.rect()));
  }
  if (!roomy) paint_cover_overlay(p, cover, item, open);
  if (!titles_) return;
  QFont title = font();
  title.setWeight(QFont::DemiBold);
  const QRect title_rect(cover.left(), cover.bottom() + 8, cover_px_, 17);
  const QRect sub_rect(cover.left(), title_rect.bottom() + 3, cover_px_, 16);
  p.setFont(title);
  p.setPen(t.text);
  p.drawText(title_rect, Qt::AlignLeft | Qt::AlignVCenter,
             QFontMetrics(title).elidedText(item.title, Qt::ElideRight, cover_px_));
  QFont sub = font();
  sub.setPointSizeF(sub.pointSizeF() * 0.9);
  p.setFont(sub);
  p.setPen(t.dim);
  p.drawText(sub_rect, Qt::AlignLeft | Qt::AlignVCenter,
             QFontMetrics(sub).elidedText(item.subtitle, Qt::ElideRight, cover_px_));
}

// Tiles without room for a highlight around them mark hover and the open album on the cover
// itself; without titles under the covers, the title shows over the cover instead.
void TileGrid::paint_cover_overlay(QPainter& p, const QRect& cover, const TileItem& item, bool open) {
  const Theme& t = theme();
  const int index = static_cast<int>(&item - items_.data());
  const bool hot = index == hover_ || open;
  if (hot && titles_) p.fillRect(cover, QColor(255, 255, 255, 22));
  if (hot && !titles_) {
    const int band = std::min(cover.height(), 58);
    QLinearGradient shade(0, cover.bottom() - band, 0, cover.bottom());
    shade.setColorAt(0, QColor(0, 0, 0, 0));
    shade.setColorAt(1, QColor(0, 0, 0, 200));
    p.fillRect(QRect(cover.left(), cover.bottom() - band + 1, cover.width(), band), shade);
    const int inner = cover.width() - 16;
    QFont title = font();
    title.setWeight(QFont::DemiBold);
    QFont sub = font();
    sub.setPointSizeF(sub.pointSizeF() * 0.88);
    const QRect sub_rect(cover.left() + 8, cover.bottom() - 21, inner, 15);
    const QRect title_rect(cover.left() + 8, sub_rect.top() - 18, inner, 17);
    p.setFont(title);
    p.setPen(Qt::white);
    p.drawText(title_rect, Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(title).elidedText(item.title, Qt::ElideRight, inner));
    p.setFont(sub);
    p.setPen(QColor(255, 255, 255, 190));
    p.drawText(sub_rect, Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(sub).elidedText(item.subtitle, Qt::ElideRight, inner));
  }
  if (titles_ && (open || (hasFocus() && index == current_))) {  // without titles, the overlay alone marks it
    p.setPen(QPen(open ? t.accent : t.faint, 2));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRectF(cover).adjusted(1, 1, -1, -1));
  }
}

void TileGrid::paintEvent(QPaintEvent*) {
  const Theme& t = theme();
  QPainter p(viewport());
  p.fillRect(viewport()->rect(), t.base);
  p.setRenderHint(QPainter::Antialiasing);
  const int scroll = verticalScrollBar()->value();
  p.translate(0, -scroll);
  const int view_top = scroll, view_bottom = scroll + viewport()->height();

  const int cols = columns();
  for (int row = 0, rows = row_count(); row < rows; ++row) {
    const int top = row_top(row);
    if (top + cell_h() < view_top) continue;
    if (top > view_bottom) break;
    for (int i = row * cols; i < std::min(count(), (row + 1) * cols); ++i) paint_tile(p, i);
  }

  if (expanded_ >= 0) {  // the caret joining the open panel to its album
    const int cx = tile_rect(expanded_).center().x();
    const int y = panel_top() + kPanelGap;
    QPolygon caret;
    caret << QPoint(cx - 9, y) << QPoint(cx, y - kPanelGap + 1) << QPoint(cx + 9, y);
    p.setPen(Qt::NoPen);
    p.setBrush(t.panel);
    p.drawPolygon(caret);
  }
}

void TileGrid::resizeEvent(QResizeEvent* e) {
  QAbstractScrollArea::resizeEvent(e);
  // Only a resize the user is watching is worth drawing cheaply. The one that comes with the grid
  // being shown (or laid out while hidden) is not a drag, and the cheap path looks pixelated.
  if (isVisible()) {
    resizing_ = true;
    settle_.start();
  }
  relayout();
}

void TileGrid::showEvent(QShowEvent* e) {
  QAbstractScrollArea::showEvent(e);
  resizing_ = false;
  settle_.stop();
}

// Covers are fetched in a few fixed sizes and scaled when drawn. Compact covers change size with
// every pixel of width, and asking the cache for each exact size would decode every visible
// cover again on every frame of a resize.
QPixmap TileGrid::cover_pixmap(ArtId art, int logical_px, bool* loading) {
  const int want = static_cast<int>(std::ceil(logical_px * devicePixelRatioF()));
  int bucket = 96;
  for (int b : {96, 128, 192, 256, 384, 512, 768, 1024}) {
    bucket = b;
    if (b >= want) break;
  }
  const int size = std::max(bucket, want > 1024 ? want : 0);
  // Mid-drag, any size already in memory will do; the right one is loaded once it settles.
  if (resizing_)
    if (QPixmap pm = covers_.cached_any(art, size); !pm.isNull()) {
      *loading = false;
      return pm;
    }
  // Never decodes here: what isn't in memory yet loads in the background and the grid repaints
  // when it arrives (meanwhile another size of the same cover, if any, stands in).
  return covers_.request(art, size, loading);
}

void TileGrid::scrollContentsBy(int, int) {
  if (expanded_ >= 0) detail_->move(margin(), panel_top() + kPanelGap - verticalScrollBar()->value());
  viewport()->update();
}

void TileGrid::mousePressEvent(QMouseEvent* e) {
  setFocus();
  if (e->button() != Qt::LeftButton) return;
  const int i = index_at(e->position().toPoint());
  if (i < 0) return;
  current_ = i;
  if (!expandable_) return emit activated(i);
  set_expanded(i == expanded_ ? -1 : i);
}

void TileGrid::mouseDoubleClickEvent(QMouseEvent* e) {
  const int i = index_at(e->position().toPoint());
  if (i >= 0 && e->button() == Qt::LeftButton) emit play_requested(i, 0, false);
}

void TileGrid::mouseMoveEvent(QMouseEvent* e) {
  const int i = index_at(e->position().toPoint());
  if (i != hover_) {
    hover_ = i;
    viewport()->update();
  }
  viewport()->setCursor(i >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

bool TileGrid::viewportEvent(QEvent* e) {
  if (e->type() == QEvent::Leave && hover_ != -1) {
    hover_ = -1;
    viewport()->update();
  }
  return QAbstractScrollArea::viewportEvent(e);
}

void TileGrid::contextMenuEvent(QContextMenuEvent* e) {
  const int i = index_at(e->pos());
  if (i >= 0) emit context_requested(i, e->globalPos());
}

void TileGrid::keyPressEvent(QKeyEvent* e) {
  if (count() == 0) return QAbstractScrollArea::keyPressEvent(e);
  const int cols = columns();
  int next = current_ < 0 ? 0 : current_;
  switch (e->key()) {
    case Qt::Key_Left: next = std::max(0, next - 1); break;
    case Qt::Key_Right: next = std::min(count() - 1, next + 1); break;
    case Qt::Key_Up: next = std::max(0, next - cols); break;
    case Qt::Key_Down: next = std::min(count() - 1, next + cols); break;
    case Qt::Key_Home: next = 0; break;
    case Qt::Key_End: next = count() - 1; break;
    case Qt::Key_Escape: set_expanded(-1); return;
    case Qt::Key_Space:
    case Qt::Key_Return:
    case Qt::Key_Enter:
      if (current_ >= 0) {
        if (!expandable_) emit activated(current_);
        else if (e->key() == Qt::Key_Space) set_expanded(current_ == expanded_ ? -1 : current_);
        else emit play_requested(current_, 0, false);
      }
      return;
    default: return QAbstractScrollArea::keyPressEvent(e);
  }
  current_ = next;
  if (expanded_ >= 0) {
    set_expanded(next);  // keep the panel following the cursor while one is open
  } else {
    auto* bar = verticalScrollBar();
    const QRect r = tile_rect(next);
    if (r.top() < bar->value()) bar->setValue(r.top() - margin());
    else if (r.bottom() > bar->value() + viewport()->height()) bar->setValue(r.bottom() - viewport()->height() + margin());
  }
  viewport()->update();
}

}  // namespace bh::ui
