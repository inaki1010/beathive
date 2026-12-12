#pragma once
#include <QWidget>

#include "ui/tile_grid.hpp"

class QLabel;
class QPushButton;
class QStackedLayout;

namespace bh::ui {

// The Genres view: a grid of genre tiles (each a collage of its biggest albums). Clicking one
// opens that genre's page: a header with Play and Shuffle, and its albums as an album grid.
class GenresView : public QWidget {
  Q_OBJECT
 public:
  GenresView(CoverCache& covers, TileGrid::DetailOf album_detail, QWidget* parent = nullptr);

  TileGrid* genres_grid() const { return genres_; }
  TileGrid* albums_grid() const { return albums_; }
  void show_overview();
  void show_genre(const QString& name, const QString& meta);
  bool showing_genre() const;

 signals:
  void backRequested();
  void playRequested(bool shuffle);


 protected:
  bool eventFilter(QObject*, QEvent*) override;

 private:
  QStackedLayout* pages_;
  TileGrid *genres_, *albums_;
  QWidget* genre_page_;
  QLabel *title_, *meta_;
};

}  // namespace bh::ui
