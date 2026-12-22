#include "ui/playlists_view.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui/glyphs.hpp"

namespace bh::ui {

namespace {
IconButton* round_button(Glyph g, const QString& tip, QWidget* parent, bool round) {
  auto* b = new IconButton(g, 40, round ? 18 : 20, parent);
  if (round) b->set_look(IconButton::Look::Round);
  b->setToolTip(tip);
  b->setCursor(Qt::PointingHandCursor);
  return b;
}
}  // namespace

PlaylistsView::PlaylistsView(CoverCache& covers, QWidget* parent) : QWidget(parent) {
  setObjectName("playlists_view");
  auto* head = new QWidget(this);
  head->setObjectName("genre_head");
  head->setAttribute(Qt::WA_StyledBackground);
  auto* title = new QLabel(tr("Playlists"), head);
  title->setObjectName("genre_title");
  meta_ = new QLabel(head);
  meta_->setObjectName("np_album");
  auto* import = new QPushButton(tr("Import M3U…"), head);
  auto* smart = new QPushButton(tr("New Smart Playlist"), head);
  auto* create = new QPushButton(tr("New Playlist"), head);
  create->setProperty("accent", true);
  for (auto* b : {import, smart, create}) b->setCursor(Qt::PointingHandCursor);

  auto* names = new QVBoxLayout;
  names->setSpacing(2);
  names->addWidget(title);
  names->addWidget(meta_);
  auto* hl = new QHBoxLayout(head);
  hl->setContentsMargins(20, 12, 20, 12);
  hl->setSpacing(10);
  hl->addLayout(names, 1);
  hl->addWidget(import, 0, Qt::AlignVCenter);
  hl->addWidget(smart, 0, Qt::AlignVCenter);
  hl->addWidget(create, 0, Qt::AlignVCenter);

  grid_ = new TileGrid(covers, [](int) { return DetailData{}; }, this);
  grid_->set_expandable(false);
  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(0);
  lay->addWidget(head);
  lay->addWidget(grid_, 1);

  connect(create, &QPushButton::clicked, this, &PlaylistsView::newRequested);
  connect(smart, &QPushButton::clicked, this, &PlaylistsView::newSmartRequested);
  connect(import, &QPushButton::clicked, this, &PlaylistsView::importRequested);
}

void PlaylistsView::set_meta(const QString& meta) { meta_->setText(meta); }

PlaylistHead::PlaylistHead(QWidget* parent) : QWidget(parent) {
  setObjectName("genre_head");
  setAttribute(Qt::WA_StyledBackground);
  auto* back = new IconButton(Glyph::Back, 34, 20, this);
  back->setToolTip(tr("All playlists (Backspace)"));
  back->setCursor(Qt::PointingHandCursor);
  back->setShortcut(QKeySequence(Qt::Key_Backspace));
  title_ = new QLabel(this);
  title_->setObjectName("genre_title");
  meta_ = new QLabel(this);
  meta_->setObjectName("np_album");
  auto* more = new QPushButton(tr("More…"), this);
  more->setCursor(Qt::PointingHandCursor);
  auto* shuffle = round_button(Glyph::Shuffle, tr("Shuffle playlist"), this, false);
  auto* play = round_button(Glyph::Play, tr("Play playlist"), this, true);

  auto* names = new QVBoxLayout;
  names->setSpacing(2);
  names->addWidget(title_);
  names->addWidget(meta_);
  auto* hl = new QHBoxLayout(this);
  hl->setContentsMargins(10, 12, 20, 12);
  hl->setSpacing(10);
  hl->addWidget(back, 0, Qt::AlignVCenter);
  hl->addLayout(names, 1);
  hl->addWidget(more, 0, Qt::AlignVCenter);
  hl->addWidget(shuffle, 0, Qt::AlignVCenter);
  hl->addWidget(play, 0, Qt::AlignVCenter);

  connect(back, &QAbstractButton::clicked, this, &PlaylistHead::backRequested);
  connect(play, &QAbstractButton::clicked, this, [this] { emit playRequested(false); });
  connect(shuffle, &QAbstractButton::clicked, this, [this] { emit playRequested(true); });
  connect(more, &QPushButton::clicked, this, [this, more] { emit menuRequested(more->mapToGlobal(QPoint(0, more->height()))); });
}

void PlaylistHead::set_playlist(const QString& name, const QString& meta) {
  title_->setText(name);
  meta_->setText(meta);
}

}  // namespace bh::ui
