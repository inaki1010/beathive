#pragma once
#include <QDialog>
#include <functional>
#include <vector>

#include "core/db/stats.hpp"
#include "ui/cover_cache.hpp"

class QButtonGroup;
class QGridLayout;
class QLabel;

namespace bh::ui {

QString listening_time(std::chrono::milliseconds t);  // "3 h 12 min"

// A single-series column chart with a tooltip per column.
class BarChart : public QWidget {
  Q_OBJECT
 public:
  struct Bar {
    int value = 0;
    QString label;    // under the axis; empty = none
    QString tooltip;
  };
  explicit BarChart(const QString& name, QWidget* parent = nullptr);
  void set_bars(std::vector<Bar> bars);
  const std::vector<Bar>& bars() const { return bars_; }

 protected:
  void paintEvent(QPaintEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void leaveEvent(QEvent*) override;

 private:
  QRectF plot() const;
  std::vector<Bar> bars_;
  int hover_ = -1;
};

// A ranked list with covers and a proportional bar behind each row; double-click plays.
class TopList : public QWidget {
  Q_OBJECT
 public:
  TopList(CoverCache& covers, const QString& title, QWidget* parent = nullptr);
  void set_rows(std::vector<db::ListeningStats::Top> rows);
 signals:
  void activated(int row);

 protected:
  void paintEvent(QPaintEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void leaveEvent(QEvent*) override;

 private:
  int row_at(const QPoint& pos) const;
  CoverCache& covers_;
  QString title_;
  std::vector<db::ListeningStats::Top> rows_;
  int hover_ = -1;
};

class StatsDialog : public QDialog {
  Q_OBJECT
 public:
  StatsDialog(db::Database& db, CoverCache& covers, QWidget* parent = nullptr);
  enum class Kind { Song, Artist, Album };

 signals:
  void play_requested(StatsDialog::Kind kind, const db::ListeningStats::Top& item);

 private:
  void load(int days);  // 0 = everything
  db::Database& db_;
  db::ListeningStats stats_;
  QButtonGroup* period_;
  QLabel* tiles_[4]{};
  QLabel* tile_notes_[4]{};
  QLabel *days_title_, *empty_;
  BarChart *days_, *hours_;
  TopList *songs_, *artists_, *albums_;
};

}  // namespace bh::ui
