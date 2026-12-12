#include "ui/cover_picker.hpp"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui/glyphs.hpp"
#include "ui/qt_util.hpp"
#include "ui/theme.hpp"

namespace bh::ui {

namespace {
constexpr int kThumb = 150;
constexpr int kArtRole = Qt::UserRole + 1;
}  // namespace

CoverPickerDialog::CoverPickerDialog(CoverCache& covers, const QString& what, std::vector<library::CoverCandidate> candidates,
                                     ArtId current, bool has_choice, AddImage add_image, QWidget* parent)
    : QDialog(parent), covers_(covers), add_image_(std::move(add_image)) {
  setWindowTitle(tr("Choose Cover"));
  setObjectName("cover_picker");
  resize(720, 520);
  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(18, 16, 18, 14);
  lay->setSpacing(10);
  auto* heading = new QLabel(tr("Choose the cover for <b>%1</b>").arg(what.toHtmlEscaped()), this);
  heading->setTextFormat(Qt::RichText);
  auto* note = new QLabel(tr("Only changes what BeatHive shows; your music files are left as they are."), this);
  note->setObjectName("np_album");
  lay->addWidget(heading);
  lay->addWidget(note);

  list_ = new QListWidget(this);
  list_->setObjectName("cover_choices");
  list_->setViewMode(QListView::IconMode);
  list_->setIconSize({kThumb, kThumb});
  list_->setGridSize({kThumb + 26, kThumb + 46});
  list_->setResizeMode(QListView::Adjust);
  list_->setMovement(QListView::Static);
  list_->setUniformItemSizes(true);
  list_->setWordWrap(true);
  list_->setTextElideMode(Qt::ElideMiddle);
  list_->setSelectionMode(QAbstractItemView::SingleSelection);
  lay->addWidget(list_, 1);
  empty_ = new QLabel(tr("No covers found next to this music. Use Add Image… to pick one from anywhere."), this);
  empty_->setAlignment(Qt::AlignCenter);
  empty_->setWordWrap(true);
  empty_->setObjectName("np_album");
  lay->addWidget(empty_);

  auto* buttons = new QDialogButtonBox(this);
  auto* add = buttons->addButton(tr("Add Image…"), QDialogButtonBox::ActionRole);
  auto* reset = buttons->addButton(tr("Use Original"), QDialogButtonBox::ResetRole);
  reset->setToolTip(tr("Forget the choice and show the cover found in the music or its folder"));
  reset->setEnabled(has_choice);
  buttons->addButton(QDialogButtonBox::Cancel);
  use_ = buttons->addButton(tr("Use This Cover"), QDialogButtonBox::AcceptRole);
  use_->setProperty("accent", true);
  use_->setDefault(true);
  lay->addWidget(buttons);

  for (const auto& c : candidates) {
    add_item(c);
    if (c.art == current) list_->setCurrentRow(list_->count() - 1);
  }
  update_state();

  connect(add, &QPushButton::clicked, this, &CoverPickerDialog::add_image_dialog);
  connect(reset, &QPushButton::clicked, this, [this] {
    use_default_ = true;
    picked_ = {};
    accept();
  });
  connect(buttons, &QDialogButtonBox::accepted, this, [this] {
    if (auto* it = list_->currentItem()) {
      picked_ = ArtId{it->data(kArtRole).toLongLong()};
      accept();
    }
  });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) {
    picked_ = ArtId{it->data(kArtRole).toLongLong()};
    accept();
  });
  connect(list_, &QListWidget::currentItemChanged, this, &CoverPickerDialog::update_state);
}

void CoverPickerDialog::add_item(const library::CoverCandidate& c) {
  // Every thumbnail on the same square canvas, so the grid lines up whatever the image's shape.
  const qreal dpr = devicePixelRatioF();
  QPixmap canvas(QSize(kThumb, kThumb) * dpr);
  canvas.setDevicePixelRatio(dpr);
  canvas.fill(Qt::transparent);
  {
    QPainter p(&canvas);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QPixmap pm = covers_.get(c.art, static_cast<int>(kThumb * dpr));
    if (pm.isNull()) {
      p.fillRect(QRect(0, 0, kThumb, kThumb), theme().raised);
      paint_glyph(p, Glyph::Note, QRectF(45, 45, 60, 60), theme().faint);
    } else {
      const QSizeF fit = QSizeF(pm.size()).scaled(QSizeF(kThumb, kThumb), Qt::KeepAspectRatio);
      p.drawPixmap(QRectF((kThumb - fit.width()) / 2, (kThumb - fit.height()) / 2, fit.width(), fit.height()), pm, QRectF(pm.rect()));
    }
  }
  auto* it = new QListWidgetItem(QIcon(canvas), qs(c.label), list_);
  it->setData(kArtRole, static_cast<qlonglong>(c.art.value));
  it->setToolTip(qs(c.label));
}

void CoverPickerDialog::add_image_dialog() {
  const QString path = QFileDialog::getOpenFileName(this, tr("Add Cover Image"), QString(),
                                                    tr("Images (*.jpg *.jpeg *.png *.webp *.bmp)"));
  if (path.isEmpty()) return;
  QString error;
  auto added = add_image_(path, error);
  if (!added) {
    QMessageBox::warning(this, tr("Add Image"), tr("Couldn't add that image: %1").arg(error));
    return;
  }
  for (int i = 0; i < list_->count(); ++i)  // already a choice: just select it
    if (list_->item(i)->data(kArtRole).toLongLong() == added->art.value) {
      list_->setCurrentRow(i);
      return;
    }
  add_item(*added);
  list_->setCurrentRow(list_->count() - 1);
  update_state();
}

void CoverPickerDialog::update_state() {
  empty_->setVisible(list_->count() == 0);
  use_->setEnabled(list_->currentItem() != nullptr);
}

}  // namespace bh::ui
