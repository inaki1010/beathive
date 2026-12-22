#pragma once
#include <QHash>
#include <QTreeWidget>
#include <QIcon>
#include <QPushButton>
#include <QWidget>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/model/playlist.hpp"
#include "core/model/track.hpp"

namespace bh::ui {

enum class NavSource { AllMusic, RecentlyAdded, RecentlyPlayed };

class NavTree : public QTreeWidget {
  Q_OBJECT
 public:
  explicit NavTree(QWidget* parent = nullptr);
  // An artist picked in the list; the source is then AllMusic.
  std::optional<std::string> current_artist() const;
  // A playlist picked in the list; the source is then AllMusic.
  std::optional<PlaylistId> current_playlist() const;
  // With notify = false the playlist is only highlighted: no selectionChanged.
  void select_playlist(PlaylistId id, bool notify = true);
  void set_playlists_visible(bool visible);
  // Replaces the playlist list, keeping the selected playlist if it is still there.
  void set_playlists(const std::vector<Playlist>& playlists);
  NavSource current_source() const;
  void select(NavSource s);
  void set_library_shortcuts_visible(bool visible);
  bool library_shortcuts_visible() const { return shortcuts_visible_; }
  // Replaces the artist list, keeping the selected artist if it is still there.
  void set_artist_icon(const std::string& name, const QIcon& icon);
  bool select_artist(const std::string& name);  // false if the list doesn't have them
  void set_artists(const std::vector<ArtistSummary>& artists, const std::map<std::string, QIcon>& icons = {});
 signals:
  void selectionChanged();
  void newPlaylistRequested();
  // Right-click on a playlist (or, with no id, on the Playlists header).
  void playlistMenuRequested(std::optional<PlaylistId> id, QPoint global);
  // Tracks dragged from the track list onto a playlist.
  void tracksDropped(PlaylistId id, std::vector<TrackId> tracks);

 private:
  void resizeEvent(QResizeEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;
  void dragEnterEvent(QDragEnterEvent*) override;
  void dragMoveEvent(QDragMoveEvent*) override;
  void dropEvent(QDropEvent*) override;
  void refresh_icons();
  QTreeWidgetItem* playlists_header_ = nullptr;
  QTreeWidgetItem* new_playlist_ = nullptr;
  QTreeWidgetItem* artists_header_ = nullptr;
  QHash<QString, QTreeWidgetItem*> artist_items_;
  QWidget* shortcuts_panel_ = nullptr;
  QWidget* scroll_spacer_ = nullptr;
  QPushButton* source_buttons_[3]{};
  NavSource source_ = NavSource::AllMusic;
  bool shortcuts_visible_ = true;
};

}  // namespace bh::ui
