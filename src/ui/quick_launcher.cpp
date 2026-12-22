#include "ui/quick_launcher.hpp"

#include <QFocusEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <algorithm>

#include "ui/theme.hpp"

namespace bh::ui {

namespace {

constexpr int kDetailRole = Qt::UserRole + 1, kKindRole = Qt::UserRole + 2, kArtRole = Qt::UserRole + 3, kGlyphRole = Qt::UserRole + 4;

class EntryDelegate : public QStyledItemDelegate {
 public:
  EntryDelegate(CoverCache& covers, QObject* parent) : QStyledItemDelegate(parent), covers_(covers) {}
  QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {100, 46}; }
  void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override {
    const Theme& t = theme();
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = o.rect.adjusted(6, 1, -6, -1);
    if (o.state & (QStyle::State_Selected | QStyle::State_MouseOver)) {
      p->setPen(Qt::NoPen);
      p->setBrush(o.state & QStyle::State_Selected ? t.accent_tint : t.hover);
      p->drawRoundedRect(r, 7, 7);
    }
    const QRect icon(r.left() + 8, r.top() + 6, 32, 32);
    bool loading = false;
    const ArtId art{i.data(kArtRole).toLongLong()};
    if (const QPixmap pm = art ? covers_.request(art, 96, &loading) : QPixmap(); !pm.isNull()) {
      p->setRenderHint(QPainter::SmoothPixmapTransform);
      p->drawPixmap(icon, pm);
    } else {
      paint_glyph(*p, static_cast<Glyph>(i.data(kGlyphRole).toInt()), icon.adjusted(6, 6, -6, -6), t.dim);
    }
    QFont small = o.font;
    small.setPointSizeF(small.pointSizeF() * 0.88);
    const QString kind = i.data(kKindRole).toString(), detail = i.data(kDetailRole).toString();
    const int kind_w = QFontMetrics(small).horizontalAdvance(kind) + 12;
    const int x = r.left() + 52, w = r.right() - kind_w - x;
    QFont bold = o.font;
    bold.setWeight(QFont::DemiBold);
    p->setFont(bold);
    p->setPen(t.text);
    p->drawText(QRect(x, r.top() + (detail.isEmpty() ? 0 : 4), w, detail.isEmpty() ? r.height() : 20), Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(bold).elidedText(i.data().toString(), Qt::ElideRight, w));
    p->setFont(small);
    p->setPen(t.dim);
    if (!detail.isEmpty())
      p->drawText(QRect(x, r.top() + 23, w, 17), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(small).elidedText(detail, Qt::ElideRight, w));
    p->setPen(t.faint);
    p->drawText(QRect(r.right() - kind_w, r.top(), kind_w - 6, r.height()), Qt::AlignRight | Qt::AlignVCenter, kind);
    p->restore();
  }

 private:
  CoverCache& covers_;
};

}  // namespace

QuickLauncher::QuickLauncher(CoverCache& covers, Search search, QWidget* parent) : QFrame(parent), search_(std::move(search)) {
  setObjectName("quick_launcher");
  setAttribute(Qt::WA_DeleteOnClose);
  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(1, 1, 1, 6);
  lay->setSpacing(4);
  input_ = new QLineEdit(this);
  input_->setObjectName("launcher_input");
  input_->setPlaceholderText(tr("Jump to a song, album, artist, playlist or command…"));
  input_->installEventFilter(this);
  list_ = new QListWidget(this);
  list_->setObjectName("launcher_list");
  list_->setItemDelegate(new EntryDelegate(covers, list_));
  list_->setFocusPolicy(Qt::NoFocus);
  list_->setMouseTracking(true);
  list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  lay->addWidget(input_);
  lay->addWidget(list_, 1);
  resize(std::min(620, parent->width() - 80), 440);
  move((parent->width() - width()) / 2, std::max(40, parent->height() / 8));
  setAttribute(Qt::WA_StyledBackground);
  connect(&covers, &CoverCache::loaded, this, [this] { list_->viewport()->update(); });
  connect(input_, &QLineEdit::textChanged, this, &QuickLauncher::refresh);
  connect(list_, &QListWidget::itemClicked, this, &QuickLauncher::run_current);
  refresh();
  show();
  raise();
  input_->setFocus();
}

int QuickLauncher::score(const QString& text, const QString& typed) {
  int total = 0;
  const auto words = typed.split(' ', Qt::SkipEmptyParts);
  if (words.isEmpty()) return 0;
  if (text.compare(typed.trimmed(), Qt::CaseInsensitive) == 0) return 1000;
  for (const auto& w : words) {
    int best = 0;
    for (qsizetype at = text.indexOf(w, 0, Qt::CaseInsensitive); at >= 0; at = text.indexOf(w, at + 1, Qt::CaseInsensitive)) {
      best = std::max(best, at == 0 ? 100 : !text[at - 1].isLetterOrNumber() ? 60 : 20);
      if (best >= 60) break;
    }
    if (!best) return 0;
    total += best;
  }
  return std::max(1, total - static_cast<int>(std::min<qsizetype>(text.size(), 60)) / 4);  // the closer in length, the better
}

void QuickLauncher::refresh() {
  entries_ = search_(input_->text().trimmed());
  list_->clear();
  for (auto& e : entries_) {
    auto* it = new QListWidgetItem(e.title, list_);
    it->setData(kDetailRole, e.detail);
    it->setData(kKindRole, e.kind);
    it->setData(kArtRole, static_cast<qlonglong>(e.art.value));
    it->setData(kGlyphRole, static_cast<int>(e.glyph));
  }
  if (!entries_.empty()) list_->setCurrentRow(0);
}

void QuickLauncher::run_current() {
  const int row = list_->currentRow();
  if (row < 0 || row >= static_cast<int>(entries_.size())) return;
  auto run = std::move(entries_[static_cast<std::size_t>(row)].run);
  close();  // first, so a dialog opened by the command isn't under this popup
  run();
}

bool QuickLauncher::eventFilter(QObject* watched, QEvent* e) {
  if (watched == input_ && e->type() == QEvent::KeyPress) {
    const int rows = list_->count(), at = list_->currentRow();
    switch (static_cast<QKeyEvent*>(e)->key()) {
      case Qt::Key_Down: if (rows) list_->setCurrentRow((at + 1) % rows); return true;
      case Qt::Key_Up: if (rows) list_->setCurrentRow((at + rows - 1) % rows); return true;
      case Qt::Key_PageDown: if (rows) list_->setCurrentRow(std::min(rows - 1, at + 8)); return true;
      case Qt::Key_PageUp: if (rows) list_->setCurrentRow(std::max(0, at - 8)); return true;
      case Qt::Key_Return:
      case Qt::Key_Enter: run_current(); return true;
      case Qt::Key_Escape: close(); return true;
      default: break;
    }
  }
  // Clicking elsewhere dismisses it; switching to another window and back doesn't.
  if (watched == input_ && e->type() == QEvent::FocusOut) {
    const auto why = static_cast<QFocusEvent*>(e)->reason();
    if (why != Qt::ActiveWindowFocusReason && why != Qt::PopupFocusReason) close();
  }
  return QFrame::eventFilter(watched, e);
}

}  // namespace bh::ui
