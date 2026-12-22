#include "ui/nav_tree.hpp"

#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHeaderView>
#include <QMimeData>
#include <QMouseEvent>
#include <QLabel>
#include <QResizeEvent>
#include <QStyle>
#include <QVBoxLayout>

#include "ui/glyphs.hpp"
#include "ui/qt_util.hpp"
#include "ui/theme.hpp"
#include "ui/track_table_model.hpp"

namespace bh::ui {

namespace {
constexpr int kArtistRole = Qt::UserRole + 3;  // the artist name (may be empty: untagged)
constexpr int kPlaylistRole = Qt::UserRole + 4;  // the playlist id

// A glyph drawn small inside the row's 42 px icon slot (which is sized for artist pictures).
QIcon small_glyph(Glyph g) {
  const QIcon full = glyph_icon(g, theme().dim, theme().accent);
  QIcon icon;
  for (auto mode : {QIcon::Normal, QIcon::Selected, QIcon::Active})
    icon.addPixmap(full.pixmap(QSize(20, 20), mode), mode);
  return icon;
}
constexpr int kShortcutsHeight = 142;
constexpr NavSource kSources[] = {NavSource::AllMusic, NavSource::RecentlyAdded, NavSource::RecentlyPlayed};
constexpr Glyph kSourceGlyphs[] = {Glyph::Note, Glyph::PlusCircle, Glyph::Clock};
}

NavTree::NavTree(QWidget* parent) : QTreeWidget(parent) {
  setObjectName("nav");
  setHeaderHidden(true);
  setIndentation(0);
  setRootIsDecorated(false);
  setEditTriggers(NoEditTriggers);
  setFrameShape(QFrame::NoFrame);
  setIconSize({42, 42});
  setMouseTracking(true);
  setFocusPolicy(Qt::NoFocus);
  setAcceptDrops(true);
  setDropIndicatorShown(true);
  setDragDropMode(DropOnly);

  QFont f = font();
  f.setBold(true);
  f.setPointSizeF(f.pointSizeF() * 0.82);
  auto section = [&](const QString& title) {
    auto* it = new QTreeWidgetItem(this, QStringList(title));
    it->setFlags(Qt::ItemIsEnabled);
    it->setFont(0, f);
    it->setData(0, Qt::ForegroundRole, QBrush(theme().faint));
    it->setSizeHint(0, QSize(0, 42));
    return it;
  };
  playlists_header_ = section(tr("PLAYLISTS"));
  playlists_header_->setExpanded(true);
  new_playlist_ = new QTreeWidgetItem(playlists_header_, QStringList(tr("New Playlist…")));
  new_playlist_->setSizeHint(0, QSize(0, 34));
  new_playlist_->setFlags(Qt::ItemIsEnabled);  // not selectable: clicking it asks for a name
  artists_header_ = section(tr("ARTISTS"));
  artists_header_->setExpanded(true);
  setViewportMargins(0, 0, 0, kShortcutsHeight);
  scroll_spacer_ = new QWidget(this);  // keeps the scroll bar above the shortcuts
  scroll_spacer_->setFixedHeight(kShortcutsHeight);
  addScrollBarWidget(scroll_spacer_, Qt::AlignBottom);
  shortcuts_panel_ = new QWidget(this);
  shortcuts_panel_->setObjectName("nav_shortcuts");
  shortcuts_panel_->setAttribute(Qt::WA_StyledBackground);
  auto* shortcuts_layout = new QVBoxLayout(shortcuts_panel_);
  shortcuts_layout->setContentsMargins(10, 8, 10, 9);
  shortcuts_layout->setSpacing(2);
  auto* library_title = new QLabel(tr("LIBRARY"), shortcuts_panel_);
  library_title->setObjectName("section_title");
  shortcuts_layout->addWidget(library_title);
  const QString source_names[] = {tr("All Music"), tr("Recently Added"), tr("Recently Played")};
  for (int i = 0; i < 3; ++i) {
    auto* button = source_buttons_[i] = new QPushButton(source_names[i], shortcuts_panel_);
    button->setObjectName("nav_shortcut");
    button->setIconSize({16, 16});
    button->setCheckable(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setMinimumHeight(30);
    shortcuts_layout->addWidget(button);
    connect(button, &QPushButton::clicked, this, [this, source = kSources[i]] {
      const bool same = !current_artist() && !current_playlist() && source_ == source;
      select(source);
      if (same) emit selectionChanged();  // still means "show me that", e.g. from Now Playing
    });
  }
  shortcuts_layout->addStretch(1);
  shortcuts_panel_->setGeometry(0, height() - kShortcutsHeight, width(), kShortcutsHeight);
  refresh_icons();
  connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &NavTree::refresh_icons);

  connect(this, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur) {
    if (cur && cur->parent()) {
      source_ = NavSource::AllMusic;
      for (auto* button : source_buttons_) button->setChecked(false);
      emit selectionChanged();
    }
  });
  select(NavSource::AllMusic);
}

NavSource NavTree::current_source() const {
  return current_artist() ? NavSource::AllMusic : source_;
}

std::optional<PlaylistId> NavTree::current_playlist() const {
  auto* it = currentItem();
  if (it && it->data(0, kPlaylistRole).isValid()) return PlaylistId{it->data(0, kPlaylistRole).toLongLong()};
  return std::nullopt;
}

void NavTree::set_playlists(const std::vector<Playlist>& playlists) {
  const auto keep = current_playlist();
  QSignalBlocker block(this);
  for (int i = playlists_header_->childCount() - 1; i >= 0; --i)
    if (playlists_header_->child(i) != new_playlist_) delete playlists_header_->takeChild(i);
  QTreeWidgetItem* reselect = nullptr;
  int at = 0;
  for (const auto& p : playlists) {
    auto* it = new QTreeWidgetItem(QStringList(qs(p.name)));
    playlists_header_->insertChild(at++, it);
    it->setData(0, kPlaylistRole, static_cast<qlonglong>(p.id.value));
    it->setIcon(0, small_glyph(Glyph::Queue));
    it->setSizeHint(0, QSize(0, 34));
    if (keep && *keep == p.id) reselect = it;
  }
  const bool lost = keep && !reselect;
  if (reselect) setCurrentItem(reselect);
  else if (lost) select(NavSource::AllMusic);
  block.unblock();
  if (lost) emit selectionChanged();
}

void NavTree::select_playlist(PlaylistId id, bool notify) {
  for (int i = 0; i < playlists_header_->childCount(); ++i) {
    auto* it = playlists_header_->child(i);
    if (it->data(0, kPlaylistRole).toLongLong() != id.value) continue;
    if (notify) {
      setCurrentItem(it);  // emits selectionChanged through currentItemChanged
    } else {
      QSignalBlocker block(this);
      setCurrentItem(it);
      source_ = NavSource::AllMusic;
      for (auto* button : source_buttons_) button->setChecked(false);
    }
    return;
  }
}

void NavTree::set_playlists_visible(bool visible) { playlists_header_->setHidden(!visible); }

void NavTree::contextMenuEvent(QContextMenuEvent* e) {
  auto* it = itemAt(e->pos());
  if (!it) return;
  if (it->data(0, kPlaylistRole).isValid())
    emit playlistMenuRequested(PlaylistId{it->data(0, kPlaylistRole).toLongLong()}, e->globalPos());
  else if (it == playlists_header_ || it == new_playlist_)
    emit playlistMenuRequested(std::nullopt, e->globalPos());
}

namespace {
bool drop_target(QTreeWidget* tree, const QPoint& pos, qlonglong* id) {
  auto* it = tree->itemAt(pos);
  if (!it || !it->data(0, kPlaylistRole).isValid()) return false;
  if (id) *id = it->data(0, kPlaylistRole).toLongLong();
  return true;
}
}  // namespace

void NavTree::dragEnterEvent(QDragEnterEvent* e) {
  if (e->mimeData()->hasFormat(TrackTableModel::kMimeType)) e->acceptProposedAction();
  else e->ignore();
}

void NavTree::dragMoveEvent(QDragMoveEvent* e) {
  if (e->mimeData()->hasFormat(TrackTableModel::kMimeType) && drop_target(this, e->position().toPoint(), nullptr)) {
    e->setDropAction(Qt::CopyAction);
    e->accept();
  } else {
    e->ignore();
  }
}

void NavTree::dropEvent(QDropEvent* e) {
  qlonglong id = 0;
  if (!e->mimeData()->hasFormat(TrackTableModel::kMimeType) || !drop_target(this, e->position().toPoint(), &id)) {
    e->ignore();
    return;
  }
  e->setDropAction(Qt::CopyAction);
  e->accept();
  emit tracksDropped(PlaylistId{id}, TrackTableModel::decode_drag(e->mimeData()).ids);
}

std::optional<std::string> NavTree::current_artist() const {
  auto* it = currentItem();
  if (it && it->data(0, kArtistRole).isValid()) return stdstr(it->data(0, kArtistRole).toString());
  return std::nullopt;
}

void NavTree::set_artists(const std::vector<ArtistSummary>& artists, const std::map<std::string, QIcon>& icons) {
  const auto keep = current_artist();
  QSignalBlocker block(this);
  setUpdatesEnabled(false);
  artist_items_.clear();
  qDeleteAll(artists_header_->takeChildren());
  QTreeWidgetItem* reselect = nullptr;
  for (const auto& a : artists) {
    auto* it = new QTreeWidgetItem(artists_header_, QStringList(a.name.empty() ? tr("[Unknown Artist]") : qs(a.name)));
    it->setData(0, kArtistRole, qs(a.name));
    artist_items_.insert(qs(a.name), it);
    if (auto icon = icons.find(a.name); icon != icons.end()) it->setIcon(0, icon->second);
    it->setSizeHint(0, QSize(0, 58));
    it->setToolTip(0, tr("%1 albums · %2 tracks").arg(a.album_count).arg(a.track_count));
    if (keep && *keep == a.name) reselect = it;
  }
  const bool lost = keep && !reselect;
  if (reselect) setCurrentItem(reselect);
  else if (lost) select(NavSource::AllMusic);
  setUpdatesEnabled(true);
  block.unblock();
  if (lost) emit selectionChanged();  // the artist vanished (e.g. a search): fall back to everything
}

void NavTree::set_artist_icon(const std::string& name, const QIcon& icon) {
  if (auto* it = artist_items_.value(qs(name))) it->setIcon(0, icon);
}

bool NavTree::select_artist(const std::string& name) {
  auto* it = artist_items_.value(qs(name));
  if (!it) return false;
  if (it != currentItem()) setCurrentItem(it);
  else emit selectionChanged();
  scrollToItem(it);
  return true;
}

void NavTree::select(NavSource s) {
  const bool changed = current_artist().has_value() || source_ != s;
  source_ = s;
  {
    QSignalBlocker block(this);
    setCurrentItem(nullptr);
    clearSelection();
  }
  for (int i = 0; i < 3; ++i) source_buttons_[i]->setChecked(kSources[i] == s);
  if (changed) emit selectionChanged();
}

// Clicking the artist that is already selected unselects it and goes back to All Music.
void NavTree::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton) {
    auto* it = itemAt(e->position().toPoint());
    if (it && it == currentItem() && it->data(0, kArtistRole).isValid()) {
      select(NavSource::AllMusic);
      return;
    }
    if (it == new_playlist_) {
      emit newPlaylistRequested();
      return;
    }
  }
  QTreeWidget::mousePressEvent(e);
}

void NavTree::set_library_shortcuts_visible(bool visible) {
  if (shortcuts_visible_ == visible) return;
  shortcuts_visible_ = visible;
  shortcuts_panel_->setVisible(visible);
  scroll_spacer_->setFixedHeight(visible ? kShortcutsHeight : 0);
  setViewportMargins(0, 0, 0, visible ? kShortcutsHeight : 0);
  resizeEvent(nullptr);
}

void NavTree::resizeEvent(QResizeEvent* e) {
  if (e) QTreeWidget::resizeEvent(e);
  if (shortcuts_panel_) shortcuts_panel_->setGeometry(0, height() - (shortcuts_visible_ ? kShortcutsHeight : 0), width(), kShortcutsHeight);
  if (shortcuts_panel_) shortcuts_panel_->raise();
}

}  // namespace bh::ui

namespace bh::ui {

// Icons are painted in theme colours, so they are rebuilt when the theme changes.
void NavTree::refresh_icons() {
  const Theme& t = theme();
  for (QTreeWidgetItemIterator it(this); *it; ++it) {
    auto* item = *it;
    if (!item->parent())
      item->setData(0, Qt::ForegroundRole, QBrush(t.faint));
    else if (item->data(0, kPlaylistRole).isValid())
      item->setIcon(0, small_glyph(Glyph::Queue));
    else if (item == new_playlist_)
      item->setIcon(0, small_glyph(Glyph::PlusCircle));
  }
  for (int i = 0; i < 3; ++i)
    source_buttons_[i]->setIcon(glyph_icon(kSourceGlyphs[i], t.dim, t.accent));
}

}  // namespace bh::ui
