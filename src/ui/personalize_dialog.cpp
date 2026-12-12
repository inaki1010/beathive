#include "ui/personalize_dialog.hpp"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCoreApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QVBoxLayout>

#include "ui/tile_grid.hpp"

namespace bh::ui {

const std::vector<AccentChoice>& accent_choices() {
  static const std::vector<AccentChoice> choices{
      {QT_TRANSLATE_NOOP("Accent", "Honey"), QColor()},          {QT_TRANSLATE_NOOP("Accent", "Coral"), QColor("#f07a5a")},
      {QT_TRANSLATE_NOOP("Accent", "Rose"), QColor("#e8638f")},  {QT_TRANSLATE_NOOP("Accent", "Violet"), QColor("#a07cf0")},
      {QT_TRANSLATE_NOOP("Accent", "Blue"), QColor("#5a9cf0")},  {QT_TRANSLATE_NOOP("Accent", "Teal"), QColor("#3cc2b0")},
      {QT_TRANSLATE_NOOP("Accent", "Green"), QColor("#7cc45a")},
  };
  return choices;
}

namespace {

// A round colour swatch; checked shows a ring around it.
class Swatch : public QAbstractButton {
 public:
  Swatch(QColor color, const QString& name, QWidget* parent) : QAbstractButton(parent), color_(std::move(color)) {
    setCheckable(true);
    setToolTip(name);
    setAccessibleName(name);
    setCursor(Qt::PointingHandCursor);
    setFixedSize(30, 30);
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor fill = color_.isValid() ? color_ : (theme().kind == ThemeKind::Light ? QColor("#d6850a") : QColor("#f2a93b"));
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawEllipse(QRectF(rect()).adjusted(5, 5, -5, -5));
    if (isChecked() || underMouse()) {
      p.setPen(QPen(isChecked() ? theme().text : theme().faint, 2));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5));
    }
  }
  void enterEvent(QEnterEvent*) override { update(); }
  void leaveEvent(QEvent*) override { update(); }

 private:
  QColor color_;
};

// Row captions share one width so the controls after them line up.
QLabel* caption(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setFixedWidth(84);
  return l;
}

QLabel* section(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setObjectName("section_title");
  return l;
}

}  // namespace

PersonalizeDialog::PersonalizeDialog(const Personalization& current, QWidget* parent) : QDialog(parent), value_(current) {
  setWindowTitle(tr("Personalize"));
  setObjectName("personalize_dialog");
  setMinimumWidth(440);
  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(22, 18, 22, 16);
  lay->setSpacing(8);

  // Appearance
  lay->addWidget(section(tr("APPEARANCE"), this));
  auto* theme_row = new QHBoxLayout;
  theme_row->addWidget(caption(tr("Theme"), this));
  theme_group_ = new QButtonGroup(this);
  for (auto [kind, label] : {std::pair{ThemeKind::Dark, tr("Dark")}, std::pair{ThemeKind::Light, tr("Light")}}) {
    auto* b = new QRadioButton(label, this);
    theme_group_->addButton(b, static_cast<int>(kind));
    theme_row->addWidget(b);
  }
  theme_row->addStretch();
  lay->addLayout(theme_row);

  auto* accent_row = new QHBoxLayout;
  accent_row->setSpacing(2);
  accent_row->addWidget(caption(tr("Accent"), this));
  accent_group_ = new QButtonGroup(this);
  const auto& accents = accent_choices();
  for (int i = 0; i < static_cast<int>(accents.size()); ++i) {
    auto* s = new Swatch(accents[static_cast<std::size_t>(i)].color, QCoreApplication::translate("Accent", accents[static_cast<std::size_t>(i)].name), this);
    accent_group_->addButton(s, i);
    accent_row->addWidget(s);
  }
  accent_row->addStretch();
  lay->addLayout(accent_row);

  // Album covers
  lay->addSpacing(10);
  lay->addWidget(section(tr("ALBUM COVERS"), this));
  auto* size_row = new QHBoxLayout;
  size_row->addWidget(caption(tr("Cover size"), this));
  cover_size_ = new QSlider(Qt::Horizontal, this);
  cover_size_->setRange(TileGrid::kMinCoverSize, TileGrid::kMaxCoverSize);
  cover_size_->setSingleStep(4);
  cover_size_->setPageStep(20);
  cover_size_label_ = new QLabel(this);
  cover_size_label_->setMinimumWidth(48);
  cover_size_label_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  size_row->addWidget(cover_size_, 1);
  size_row->addWidget(cover_size_label_);
  lay->addLayout(size_row);
  compact_ = new QCheckBox(tr("Compact grid (tight gaps, covers fill the width)"), this);
  titles_ = new QCheckBox(tr("Show album and artist under covers"), this);
  titles_->setToolTip(tr("When off, they show over a cover while you point at it."));
  lay->addWidget(compact_);
  lay->addWidget(titles_);

  // Sidebar
  lay->addSpacing(10);
  lay->addWidget(section(tr("SIDEBAR"), this));
  shortcuts_ = new QCheckBox(tr("Show the Library shortcuts (All Music, Recently Added, Recently Played)"), this);
  lay->addWidget(shortcuts_);

  // Now playing
  lay->addSpacing(10);
  lay->addWidget(section(tr("NOW PLAYING"), this));
  stage_album_ = new QCheckBox(tr("Show the album cover beside the lyrics"), this);
  stage_controls_ = new QCheckBox(tr("Show playback controls in fullscreen"), this);
  lay->addWidget(stage_album_);
  lay->addWidget(stage_controls_);

  lay->addSpacing(12);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  auto* reset = buttons->addButton(tr("Reset to Defaults"), QDialogButtonBox::ResetRole);
  lay->addWidget(buttons);

  load(current);

  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(reset, &QPushButton::clicked, this, [this] {
    load(Personalization{});
    edited();
  });
  connect(theme_group_, &QButtonGroup::idClicked, this, &PersonalizeDialog::edited);
  connect(accent_group_, &QButtonGroup::idClicked, this, &PersonalizeDialog::edited);
  connect(cover_size_, &QSlider::valueChanged, this, &PersonalizeDialog::edited);
  for (auto* box : {compact_, titles_, shortcuts_, stage_album_, stage_controls_})
    connect(box, &QCheckBox::toggled, this, &PersonalizeDialog::edited);
}

void PersonalizeDialog::load(const Personalization& p) {
  loading_ = true;
  theme_group_->button(static_cast<int>(p.theme))->setChecked(true);
  const auto& accents = accent_choices();
  int accent = 0;
  for (int i = 0; i < static_cast<int>(accents.size()); ++i)
    if (accents[static_cast<std::size_t>(i)].color == p.accent) accent = i;
  accent_group_->button(accent)->setChecked(true);
  cover_size_->setValue(p.cover_size);
  cover_size_label_->setText(tr("%1 px").arg(p.cover_size));
  compact_->setChecked(p.compact_covers);
  titles_->setChecked(p.cover_titles);
  shortcuts_->setChecked(p.library_shortcuts);
  stage_album_->setChecked(p.stage_album_layout);
  stage_controls_->setChecked(p.stage_controls);
  loading_ = false;
}

void PersonalizeDialog::edited() {
  if (loading_) return;
  Personalization p;
  p.theme = static_cast<ThemeKind>(theme_group_->checkedId());
  p.accent = accent_choices()[static_cast<std::size_t>(std::max(0, accent_group_->checkedId()))].color;
  p.cover_size = cover_size_->value();
  p.compact_covers = compact_->isChecked();
  p.cover_titles = titles_->isChecked();
  p.library_shortcuts = shortcuts_->isChecked();
  p.stage_album_layout = stage_album_->isChecked();
  p.stage_controls = stage_controls_->isChecked();
  cover_size_label_->setText(tr("%1 px").arg(p.cover_size));
  if (p == value_) return;
  value_ = p;
  emit changed(value_);
}

}  // namespace bh::ui
