#pragma once
#include <QScrollArea>
#include <QVariantAnimation>
#include <vector>

#include "ui/cover_cache.hpp"
#include "ui/tile_grid.hpp"

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace bh::ui {

// One line of tiles that scrolls sideways. Clicking a tile opens it; the round button that shows
// on hover plays it.
class Shelf : public QWidget {
  Q_OBJECT
 public:
  // Cards are wide tiles with the text over the artwork; covers have it underneath.
  enum class Look { Covers, Cards };
  Shelf(CoverCache& covers, const QString& title, Look look, QWidget* parent = nullptr);
  void set_items(std::vector<TileItem> items);
  int count() const { return static_cast<int>(items_.size()); }
  QRect tile_rect(int index) const;  // widget coordinates

 signals:
  void activated(int index);
  void play_requested(int index);
  void context_requested(int index, const QPoint& global);

 protected:
  void paintEvent(QPaintEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void leaveEvent(QEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void keyPressEvent(QKeyEvent*) override;
  void focusInEvent(QFocusEvent*) override { update(); }
  void focusOutEvent(QFocusEvent*) override { update(); }

 private:
  int tile_w() const;
  int cover_h() const;
  int max_offset() const;
  int index_at(const QPoint& pos) const;
  QRect play_rect(int index) const;
  void scroll_to(int offset, bool animated);
  void update_arrows();
  void set_hover(const QPoint& pos);
  void paint_tile(QPainter& p, int index);

  CoverCache& covers_;
  Look look_;
  std::vector<TileItem> items_;
  QLabel* title_;
  IconButton *back_, *forward_;
  QVariantAnimation glide_;
  int offset_ = 0;
  int hover_ = -1;
  int current_ = 0;
  bool over_play_ = false;
};

// The Home tab: what to put on next. A greeting, one-click mixes, and shelves of albums picked
// from the listening history.
class HomeView : public QScrollArea {
  Q_OBJECT
 public:
  enum Row { Mixes, Recent, OnRepeat, Fresh, Forgotten, Surprise, RowCount };
  explicit HomeView(CoverCache& covers, QWidget* parent = nullptr);
  void set_summary(const QString& text);
  void set_row(Row row, std::vector<TileItem> items);  // an empty row is hidden
  Shelf* shelf(Row row) const { return shelves_[row]; }

 signals:
  void shuffle_all_requested();
  void stats_requested();
  void activated(int row, int index);
  void play_requested(int row, int index);
  void context_requested(int row, int index, const QPoint& global);

 protected:
  void showEvent(QShowEvent*) override;

 private:
  void greet();
  QLabel *greeting_, *summary_;
  Shelf* shelves_[RowCount]{};
};

}  // namespace bh::ui
