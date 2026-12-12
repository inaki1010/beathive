#include "ui/lastfm_dialog.hpp"

#include <QCheckBox>
#include <QDesktopServices>
#include <QGridLayout>
#include <QSpinBox>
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

  // Heading: the Last.fm wordmark.
  auto* logo = new QLabel(this);
  {
    QPixmap pm(QStringLiteral(":/images/lastfm-logo.png"));
    const int h = 34;
    pm = pm.scaledToHeight(static_cast<int>(h * dpr), Qt::SmoothTransformation);
    pm.setDevicePixelRatio(dpr);
    logo->setPixmap(pm);
    logo->setAccessibleName(tr("Last.fm"));
  }
  layout->addWidget(logo, 0, Qt::AlignLeft);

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
  l->addWidget(text(tr("Approve BeatHive on last.fm in your browser; this window updates by itself."), connect_page_, "np_album"));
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

  // When a song counts: a percentage and/or a time, the earliest winning.
  rule_box_ = new QWidget(connected_page_);
  auto* rule = new QGridLayout(rule_box_);
  rule->setContentsMargins(26, 0, 0, 0);
  rule->setHorizontalSpacing(8);
  rule->setVerticalSpacing(6);
  by_percent_ = new QCheckBox(tr("After"), rule_box_);
  percent_ = new QSpinBox(rule_box_);
  percent_->setRange(LastFmScrobbler::kMinPercent, LastFmScrobbler::kMaxPercent);
  percent_->setSingleStep(5);
  percent_->setSuffix(tr(" %"));
  by_time_ = new QCheckBox(tr("or after"), rule_box_);
  minutes_ = new QSpinBox(rule_box_);
  minutes_->setRange(LastFmScrobbler::kMinMinutes, LastFmScrobbler::kMaxMinutes);
  minutes_->setSuffix(tr(" min"));
  rule->addWidget(by_percent_, 0, 0);
  rule->addWidget(percent_, 0, 1);
  rule->addWidget(text(tr("of the song"), rule_box_, nullptr, false), 0, 2);
  rule->addWidget(by_time_, 1, 0);
  rule->addWidget(minutes_, 1, 1);
  rule->addWidget(text(tr("of listening"), rule_box_, nullptr, false), 1, 2);
  rule->setColumnStretch(3, 1);
  l->addWidget(rule_box_);

  hearts_ = new QCheckBox(tr("Send hearts to Last.fm as loved tracks"), connected_page_);
  l->addWidget(hearts_);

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
    rule_box_->setEnabled(on);
    emit scrobblingToggled(on);
  });
  connect(hearts_, &QCheckBox::toggled, this, [this](bool on) { lastfm_.set_sync_hearts(on); });
  auto save_rule = [this] {
    LastFmScrobbler::ScrobbleRule r{by_percent_->isChecked(), percent_->value(), by_time_->isChecked(), minutes_->value()};
    if (!r.by_percent && !r.by_time) {  // keep at least one: untick the last and the other comes back
      r.by_percent = true;
      const QSignalBlocker block(by_percent_);
      by_percent_->setChecked(true);
    }
    percent_->setEnabled(r.by_percent);
    minutes_->setEnabled(r.by_time);
    lastfm_.set_rule(r);
  };
  connect(by_percent_, &QCheckBox::toggled, this, save_rule);
  connect(by_time_, &QCheckBox::toggled, this, save_rule);
  connect(percent_, &QSpinBox::valueChanged, this, save_rule);
  connect(minutes_, &QSpinBox::valueChanged, this, save_rule);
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
    {
      const QSignalBlocker b1(scrobble_), b2(hearts_), b3(by_percent_), b4(by_time_), b5(percent_), b6(minutes_);
      scrobble_->setChecked(lastfm_.enabled());
      hearts_->setChecked(lastfm_.sync_hearts());
      const auto r = lastfm_.rule();
      by_percent_->setChecked(r.by_percent || !r.by_time);
      percent_->setValue(r.percent);
      by_time_->setChecked(r.by_time);
      minutes_->setValue(r.minutes);
      percent_->setEnabled(r.by_percent || !r.by_time);
      minutes_->setEnabled(r.by_time);
      rule_box_->setEnabled(lastfm_.enabled());
    }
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
