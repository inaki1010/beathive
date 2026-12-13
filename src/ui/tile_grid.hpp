#pragma once
#include <QAbstractScrollArea>
#include <QTimer>
#include <functional>
#include <vector>

#include "core/model/track.hpp"
#include "ui/cover_cache.hpp"
#include "ui/glyphs.hpp"
#include "core/playback/engine.hpp"

class QLabel;
class QPushButton;
class IconButton;
class QTableWidget;

namespace bh::ui {

// One tile in a TileGrid.
struct TileItem {
  QString title;
  QString subtitle;
  QString key;  // identifies the item across reloads, so an open panel stays open
  ArtId art;    // none: a placeholder is drawn
  std::vector<ArtId> mosaic;  // four or more: drawn as a 2x2 collage instead of `art`
};

TileItem album_item(const AlbumSummary& a);  // "Title" / "Artist · Year"

// What the panel under an opened tile shows.
struct DetailData {
  QString title;
  QString meta;
  std::vector<const Track*> tracks;
};
// "lead · 5 tracks · 38 min"
QString track_meta(const QString& lead, const std::vector<const Track*>& tracks);

// The track list that opens under a clicked tile.
class TileDetail : public QWidget {
  Q_OBJECT
 public:
  explicit TileDetail(QWidget* parent = nullptr);
  void show_detail(const DetailData& data);
  void set_playback(TrackId id, playback::PlayState state);
  bool album_current() const { return album_current_; }
  static int height_for(std::size_t tracks);

 protected:
  bool eventFilter(QObject* watched, QEvent* e) override;

 signals:
  void play_requested(int start_row);
  void rating_requested(TrackId track, int stars);
  void loved_requested(TrackId track, bool loved);
  void context_requested(int row, const QPoint& global_pos);  // right-click on a song

 private:
  QLabel *title_, *meta_;
  IconButton* play_;
  std::vector<TrackId> ids_;  // not Track pointers: the cache may drop rows while this is open
  bool album_current_ = false;
  QTableWidget* table_;
};

// A wrapping grid of album covers. Clicking a tile opens its track list in a
// full-width panel under that row of tiles; clicking it again (or Esc) closes it.
class TileGrid : public QAbstractScrollArea {
  Q_OBJECT
 public:
  using DetailOf = std::function<DetailData(int index)>;
  TileGrid(CoverCache& covers, DetailOf detail_of, QWidget* parent = nullptr);

  void set_items(std::vector<TileItem> items);
  void set_playback(TrackId id, playback::PlayState state);
  int count() const { return static_cast<int>(items_.size()); }
  int expanded() const { return expanded_; }
  void set_expanded(int index);  // -1 closes
  // Off: a click emits activated() instead of opening a track panel under the tile.
  void set_expandable(bool on) { expandable_ = on; }
  // Compact: covers packed with a hairline gap and stretched to fill the width.
  void set_compact(bool on);
  bool compact() const { return compact_; }
  // How big covers are (compact covers aim for this size, then stretch to fill the width).
  static constexpr int kMinCoverSize = 100, kMaxCoverSize = 280, kDefaultCoverSize = 168;
  void set_cover_size(int px);
  int cover_size() const { return base_cover_; }
  // Without titles, a cover's title shows over it while hovered.
  void set_titles_visible(bool on);
  bool titles_visible() const { return titles_; }


 signals:
  void play_requested(int index, int start_row, bool album_current);
  void context_requested(int index, const QPoint& global_pos);
  void activated(int index);  // clicked, when not expandable
  void track_context_requested(int index, int row, const QPoint& global_pos);  // a song in the open panel
  void rating_requested(TrackId track, int stars);
  void loved_requested(TrackId track, bool loved);

 protected:
  void paintEvent(QPaintEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  void showEvent(QShowEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;
  void keyPressEvent(QKeyEvent*) override;
  void scrollContentsBy(int, int) override;
  bool viewportEvent(QEvent*) override;

 private:
  int columns() const;
  int pad() const;
  int margin() const;
  int cell_w() const;
  int cell_h() const;
  void update_metrics();
  QPixmap cover_pixmap(ArtId art, int logical_px, bool* loading);
  void paint_cover_overlay(QPainter& p, const QRect& cover, const TileItem& item, bool open);
  int grid_left() const;
  int row_count() const;
  int row_top(int row) const;   // content coordinates
  int panel_top() const;        // top of the open panel (just under its row of covers)
  int panel_height() const;
  int content_height() const;
  int index_at(const QPoint& viewport_pos) const;
  QRect tile_rect(int index) const;  // content coordinates
  void relayout();
  void paint_tile(QPainter& p, int index);
  void reveal_panel();

  CoverCache& covers_;
  DetailOf detail_of_;
  TileDetail* detail_;
  std::vector<TileItem> items_;
  TrackId playing_track_;
  playback::PlayState playback_state_ = playback::PlayState::Stopped;
  int expanded_ = -1;
  int current_ = -1;
  int hover_ = -1;
  bool expandable_ = true;
  bool compact_ = false;
  bool resizing_ = false;  // a resize is in progress: cheaper cover scaling until it settles
  QTimer settle_;
  bool titles_ = true;
  int base_cover_ = kDefaultCoverSize;
  int cover_px_ = kDefaultCoverSize;
  int compact_columns_ = 1;
};

}  // namespace bh::ui
