#include "ui/mini_player.hpp"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QVBoxLayout>
#include <QWindow>

namespace bh::ui {

MiniPlayer::MiniPlayer(QWidget* parent) : QWidget(parent, Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint) {
  setObjectName("mini_player");
  setAttribute(Qt::WA_StyledBackground);
  setWindowTitle(tr("BeatHive Mini Player"));
  setFixedSize(380, 96);
  cover_ = new CoverView(6, this);
  cover_->setFixedSize(76, 76);
  cover_->setAttribute(Qt::WA_TransparentForMouseEvents);
  title_ = new ElidedLabel(this);
  title_->setObjectName("tp_title");
  artist_ = new ElidedLabel(this);
  artist_->setObjectName("tp_artist");
  prev_ = new IconButton(Glyph::Prev, 30, 18, this);
  prev_->setToolTip(tr("Previous"));
  play_ = new IconButton(Glyph::Play, 36, 19, this);
  play_->set_look(IconButton::Look::Round);
  next_ = new IconButton(Glyph::Next, 30, 18, this);
  next_->setToolTip(tr("Next"));
  auto* expand = new IconButton(Glyph::Expand, 26, 15, this);
  expand->setObjectName("mini_expand");
  expand->setToolTip(tr("Back to the full window (Esc)"));
  seek_ = new SeekSlider(this);
  seek_->setRange(0, 0);
  seek_->setEnabled(false);

  auto* names = new QVBoxLayout;
  names->setSpacing(1);
  names->addWidget(title_);
  names->addWidget(artist_);
  auto* top = new QHBoxLayout;
  top->setSpacing(4);
  top->addLayout(names, 1);
  for (auto* b : {prev_, play_, next_, expand}) top->addWidget(b);
  auto* right = new QVBoxLayout;
  right->setSpacing(4);
  right->addLayout(top, 1);
  right->addWidget(seek_);
  auto* lay = new QHBoxLayout(this);
  lay->setContentsMargins(10, 10, 12, 8);
  lay->setSpacing(12);
  lay->addWidget(cover_);
  lay->addLayout(right, 1);

  connect(prev_, &QAbstractButton::clicked, this, &MiniPlayer::previousClicked);
  connect(play_, &QAbstractButton::clicked, this, &MiniPlayer::playPauseClicked);
  connect(next_, &QAbstractButton::clicked, this, &MiniPlayer::nextClicked);
  connect(expand, &QAbstractButton::clicked, this, &MiniPlayer::expandRequested);
  connect(seek_, &QSlider::sliderReleased, this, [this] { emit seekRequested(seek_->sliderPosition()); });
}

void MiniPlayer::set_track(const QString& title, const QString& artist, const QPixmap& cover) {
  title_->setText(title.isEmpty() ? tr("Nothing playing") : title);
  artist_->setText(artist);
  cover_->set_pixmap(cover);
  if (title.isEmpty()) set_position({}, {});
}

void MiniPlayer::set_state(playback::PlayState s) {
  const bool playing = s == playback::PlayState::Playing;
  play_->set_glyph(playing ? Glyph::Pause : Glyph::Play);
  play_->setToolTip(playing ? tr("Pause") : tr("Play"));
}

void MiniPlayer::set_position(std::chrono::milliseconds at, std::chrono::milliseconds length) {
  if (seek_->isSliderDown()) return;
  seek_->setEnabled(length.count() > 0);
  seek_->setRange(0, static_cast<int>(length.count()));
  seek_->setValue(static_cast<int>(at.count()));
}

void MiniPlayer::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton && windowHandle()) windowHandle()->startSystemMove();
}
void MiniPlayer::mouseDoubleClickEvent(QMouseEvent*) { emit expandRequested(); }
void MiniPlayer::keyPressEvent(QKeyEvent* e) {
  if (e->key() == Qt::Key_Escape) emit expandRequested();
  else if (e->key() == Qt::Key_Space) emit playPauseClicked();
  else QWidget::keyPressEvent(e);
}
void MiniPlayer::closeEvent(QCloseEvent* e) {
  e->ignore();  // closed by the window manager: the main window must not be left hidden
  emit expandRequested();
}

}  // namespace bh::ui
