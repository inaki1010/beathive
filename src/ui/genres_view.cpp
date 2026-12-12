#include "ui/genres_view.hpp"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QStackedLayout>
#include <QVBoxLayout>

#include "ui/glyphs.hpp"
#include "ui/theme.hpp"

namespace bh::ui {

GenresView::GenresView(CoverCache& covers, TileGrid::DetailOf album_detail, QWidget* parent) : QWidget(parent) {
  setObjectName("genres_view");
  genres_ = new TileGrid(covers, [](int) { return DetailData{}; }, this);
  genres_->set_expandable(false);

  genre_page_ = new QWidget(this);
  auto* head = new QWidget(genre_page_);
  head->setObjectName("genre_head");
  head->setAttribute(Qt::WA_StyledBackground);
  auto* back = new IconButton(Glyph::Back, 34, 20, head);
  back->setToolTip(tr("All genres (Esc)"));
  back->setCursor(Qt::PointingHandCursor);
  back->setShortcut(QKeySequence(Qt::Key_Backspace));
  title_ = new QLabel(head);
  title_->setObjectName("genre_title");
  meta_ = new QLabel(head);
  meta_->setObjectName("np_album");
  auto* play = new IconButton(Glyph::Play, 40, 18, head);
  play->set_look(IconButton::Look::Round);
  play->setToolTip(tr("Play genre"));
  play->setCursor(Qt::PointingHandCursor);
  auto* shuffle = new IconButton(Glyph::Shuffle, 40, 20, head);
  shuffle->setToolTip(tr("Shuffle genre"));
  shuffle->setCursor(Qt::PointingHandCursor);

  auto* names = new QVBoxLayout;
  names->setSpacing(2);
  names->addWidget(title_);
  names->addWidget(meta_);
  auto* hl = new QHBoxLayout(head);
  hl->setContentsMargins(10, 12, 20, 12);
  hl->setSpacing(10);
  hl->addWidget(back, 0, Qt::AlignVCenter);
  hl->addLayout(names, 1);
  hl->addWidget(shuffle, 0, Qt::AlignVCenter);
  hl->addWidget(play, 0, Qt::AlignVCenter);

  albums_ = new TileGrid(covers, std::move(album_detail), genre_page_);
  auto* gl = new QVBoxLayout(genre_page_);
  gl->setContentsMargins(0, 0, 0, 0);
  gl->setSpacing(0);
  gl->addWidget(head);
  gl->addWidget(albums_, 1);

  pages_ = new QStackedLayout(this);
  pages_->addWidget(genres_);
  pages_->addWidget(genre_page_);

  connect(back, &QAbstractButton::clicked, this, &GenresView::backRequested);
  connect(play, &QAbstractButton::clicked, this, [this] { emit playRequested(false); });
  connect(shuffle, &QAbstractButton::clicked, this, [this] { emit playRequested(true); });
  // Esc in the album grid first closes an open album; with none open it goes back.
  albums_->installEventFilter(this);
}

void GenresView::show_overview() { pages_->setCurrentWidget(genres_); }

void GenresView::show_genre(const QString& name, const QString& meta) {
  title_->setText(name);
  meta_->setText(meta);
  pages_->setCurrentWidget(genre_page_);
}

bool GenresView::showing_genre() const { return pages_->currentWidget() == genre_page_; }

bool GenresView::eventFilter(QObject* watched, QEvent* e) {
  if (watched == albums_ && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape &&
      albums_->expanded() < 0) {
    emit backRequested();
    return true;
  }
  return QWidget::eventFilter(watched, e);
}

}  // namespace bh::ui
