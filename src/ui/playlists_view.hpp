#pragma once
#include <QWidget>

#include "ui/tile_grid.hpp"

class QLabel;

namespace bh::ui {

// The Playlists tab's overview: a heading with New Playlist / Import, over a grid of playlist
// tiles (each a collage of the covers in it). Opening a playlist shows its songs in the track
// list, under a PlaylistHead.
class PlaylistsView : public QWidget {
  Q_OBJECT
 public:
  explicit PlaylistsView(CoverCache& covers, QWidget* parent = nullptr);
  TileGrid* grid() const { return grid_; }
  void set_meta(const QString& meta);

 signals:
  void newRequested();
  void newSmartRequested();
  void importRequested();

 private:
  TileGrid* grid_;
  QLabel* meta_;
};

// The strip above the track list while a playlist is open: back, name, counts, shuffle, play.
class PlaylistHead : public QWidget {
  Q_OBJECT
 public:
  explicit PlaylistHead(QWidget* parent = nullptr);
  void set_playlist(const QString& name, const QString& meta);

 signals:
  void backRequested();
  void playRequested(bool shuffle);
  void menuRequested(const QPoint& global);

 private:
  QLabel *title_, *meta_;
};

}  // namespace bh::ui
