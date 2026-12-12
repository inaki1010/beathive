#include "ui/lastfm_dialog.hpp"

#include <QCheckBox>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "ui/glyphs.hpp"
#include "ui/lastfm_scrobbler.hpp"
#include "ui/theme.hpp"
#include "ui/track_delegate.hpp"

namespace bh::ui {

namespace {
const QColor kLastFmRed(0xD5, 0x10, 0x07);

// A round badge: a glyph, or a letter (the account's initial), on a coloured disc.
QPixmap badge(int size, const QColor& bg, const QString& letter, Glyph glyph, qreal dpr) {
  QPixmap pm(QSize(size, size) * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(bg);
  p.drawEllipse(QRectF(0, 0, size, size));
  if (!letter.isEmpty()) {
    QFont f;
    f.setPixelSize(size * 4 / 9);
    f.setBold(true);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, letter.left(1).toUpper());
  } else {
    const qreal g = size * 0.5;
    paint_glyph(p, glyph, QRectF((size - g) / 2, (size - g) / 2, g, g), Qt::white);
  }
  return pm;
}

QLabel* text(const QString& s, QWidget* parent, const char* object = nullptr, bool wrap = true) {
  auto* l = new QLabel(s, parent);
  if (object) l->setObjectName(object);
  l->setWordWrap(wrap);
  return l;
}

QWidget* page(QWidget* parent, QVBoxLayout** lay) {
  auto* w = new QWidget(parent);
  *lay = new QVBoxLayout(w);
  (*lay)->setContentsMargins(0, 0, 0, 0);
  (*lay)->setSpacing(10);
  return w;
}
}  // namespace

LastFmDialog::LastFmDialog(LastFmScrobbler& lastfm, QWidget* parent) : QDialog(parent), lastfm_(lastfm) {
  setObjectName("lastfm_dialog");
  setWindowTitle(tr("Last.fm"));
  setFixedWidth(460);
  const qreal dpr = devicePixelRatioF();

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 22, 24, 18);
  layout->setSpacing(16);

  // Heading: badge, name, one line on what it does.
  auto* logo = new QLabel(this);
  logo->setPixmap(badge(48, kLastFmRed, {}, Glyph::Note, dpr));
  auto* heading = new QVBoxLayout;
  heading->setSpacing(2);
  heading->addWidget(text(tr("Last.fm"), this, "genre_title", false));
  heading->addWidget(text(tr("Keep a record of what you listen to, and share the songs you heart."), this, "np_album"));
  auto* top = new QHBoxLayout;
  top->setSpacing(14);
  top->addWidget(logo, 0, Qt::AlignTop);
  top->addLayout(heading, 1);
  layout->addLayout(top);

  pages_ = new QStackedWidget(this);
  layout->addWidget(pages_);

  // Not connected.
  QVBoxLayout* l = nullptr;
  connect_page_ = page(pages_, &l);
  auto* connect_button = new QPushButton(tr("Connect Last.fm account"), connect_page_);
  connect_button->setProperty("accent", true);
  connect_button->setMinimumHeight(38);
  connect_button->setCursor(Qt::PointingHandCursor);
  l->addWidget(connect_button);
  l->addWidget(text(tr("Your browser opens last.fm. Sign in there and click <b>Yes, allow access</b>; this window "
                       "updates by itself. BeatHive never sees your password."),
                    connect_page_, "np_album"));
  error_ = text({}, connect_page_);
  error_->setStyleSheet(QStringLiteral("color: %1;").arg(TrackDelegate::heart_color().name()));
  error_->hide();
  l->addWidget(error_);

  // Waiting for approval in the browser.
  waiting_page_ = page(pages_, &l);
  l->addWidget(text(tr("<b>Waiting for you to approve BeatHive in your browser…</b>"), waiting_page_));
  waiting_link_ = text({}, waiting_page_, "np_album");
  waiting_link_->setOpenExternalLinks(true);
  l->addWidget(waiting_link_);
  auto* cancel = new QPushButton(tr("Cancel"), waiting_page_);
  l->addWidget(cancel, 0, Qt::AlignLeft);

  // Connected.
  connected_page_ = page(pages_, &l);
  auto* card = new QWidget(connected_page_);
  card->setObjectName("album_detail");  // the rounded panel style
  card->setAttribute(Qt::WA_StyledBackground);
  avatar_ = new QLabel(card);
  account_ = text({}, card, nullptr, false);
  auto* connected_note = text(tr("Connected"), card, "np_album", false);
  profile_ = new QPushButton(tr("View profile"), card);
  profile_->setObjectName("flat");
  profile_->setCursor(Qt::PointingHandCursor);
  auto* disconnect = new QPushButton(tr("Disconnect"), card);
  disconnect->setObjectName("flat");
  disconnect->setCursor(Qt::PointingHandCursor);
  auto* names = new QVBoxLayout;
  names->setSpacing(0);
  names->addWidget(account_);
  names->addWidget(connected_note);
  auto* card_lay = new QHBoxLayout(card);
  card_lay->setContentsMargins(14, 12, 10, 12);
  card_lay->setSpacing(12);
  card_lay->addWidget(avatar_);
  card_lay->addLayout(names, 1);
  card_lay->addWidget(profile_);
  card_lay->addWidget(disconnect);
  l->addWidget(card);
  scrobble_ = new QCheckBox(tr("Scrobble the songs I play"), connected_page_);
  l->addWidget(scrobble_);
  l->addWidget(text(tr("A song is scrobbled once half of it, or four minutes, has played. Hearts you give songs "
                       "are sent to Last.fm as loved tracks."),
                    connected_page_, "np_album"));

  // This build has no API key.
  unavailable_page_ = page(pages_, &l);
  l->addWidget(text(tr("Last.fm isn't available in this build of BeatHive."), unavailable_page_));

  for (auto* w : {connect_page_, waiting_page_, connected_page_, unavailable_page_}) pages_->addWidget(w);

  auto* close = new QPushButton(tr("Close"), this);
  auto* bottom = new QHBoxLayout;
  bottom->addStretch(1);
  bottom->addWidget(close);
  layout->addLayout(bottom);

  connect(close, &QPushButton::clicked, this, &QDialog::accept);
  connect(connect_button, &QPushButton::clicked, this, [this] {
    error_->hide();
    lastfm_.connect_account();
  });
  connect(cancel, &QPushButton::clicked, this, [this] { lastfm_.cancel_connect(); });
  connect(disconnect, &QPushButton::clicked, this, [this] { lastfm_.disconnect_account(); });
  connect(profile_, &QPushButton::clicked, this, [this] {
    QDesktopServices::openUrl(QUrl("https://www.last.fm/user/" + QUrl::toPercentEncoding(lastfm_.username())));
  });
  connect(scrobble_, &QCheckBox::toggled, this, [this](bool on) {
    lastfm_.set_enabled(on);
    emit scrobblingToggled(on);
  });
  connect(&lastfm_, &LastFmScrobbler::state_changed, this, &LastFmDialog::refresh);
  connect(&lastfm_, &LastFmScrobbler::authorization_url_ready, this, [this](const QUrl& url) {
    waiting_link_->setText(tr("Nothing opened? <a href=\"%1\">Open the Last.fm page</a>").arg(url.toString(QUrl::FullyEncoded)));
  });
  connect(&lastfm_, &LastFmScrobbler::authorization_finished, this, [this](bool success, const QString& msg) {
    error_->setVisible(!success);
    error_->setText(msg);
    refresh();
  });
  refresh();
}

void LastFmDialog::refresh() {
  if (!lastfm_.available()) {
    pages_->setCurrentWidget(unavailable_page_);
  } else if (lastfm_.connected()) {
    const QString name = lastfm_.username();
    avatar_->setPixmap(badge(40, kLastFmRed, name.isEmpty() ? QStringLiteral("?") : name, Glyph::Note, devicePixelRatioF()));
    account_->setText(QStringLiteral("<b>%1</b>").arg(name.toHtmlEscaped()));
    const QSignalBlocker block(scrobble_);
    scrobble_->setChecked(lastfm_.enabled());
    pages_->setCurrentWidget(connected_page_);
  } else if (lastfm_.connecting()) {
    if (pages_->currentWidget() != waiting_page_) waiting_link_->setText(tr("Opening last.fm in your browser…"));
    pages_->setCurrentWidget(waiting_page_);
  } else {
    pages_->setCurrentWidget(connect_page_);
  }
  // Each page has its own height; fit the window to the one showing.
  for (int i = 0; i < pages_->count(); ++i)
    pages_->widget(i)->setSizePolicy(QSizePolicy::Preferred, pages_->widget(i) == pages_->currentWidget() ? QSizePolicy::Preferred : QSizePolicy::Ignored);
  pages_->adjustSize();
  adjustSize();
}

}  // namespace bh::ui
