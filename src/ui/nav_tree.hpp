#pragma once
#include <QTreeWidget>
#include <QIcon>
#include <QPushButton>
#include <QWidget>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/model/track.hpp"

namespace bh::ui {

enum class NavSource { AllMusic, RecentlyAdded, RecentlyPlayed };

class NavTree : public QTreeWidget {
  Q_OBJECT
 public:
  explicit NavTree(QWidget* parent = nullptr);
  // An artist picked in the list; the source is then AllMusic.
  std::optional<std::string> current_artist() const;
  NavSource current_source() const;
  void select(NavSource s);
  void set_library_shortcuts_visible(bool visible);
  bool library_shortcuts_visible() const { return shortcuts_visible_; }
  // Replaces the artist list, keeping the selected artist if it is still there.
  void set_artists(const std::vector<ArtistSummary>& artists, const std::map<std::string, QIcon>& icons = {});
 signals:
  void selectionChanged();

 private:
  void resizeEvent(QResizeEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void refresh_icons();
  QTreeWidgetItem* artists_header_ = nullptr;
  QWidget* shortcuts_panel_ = nullptr;
  QPushButton* source_buttons_[3]{};
  NavSource source_ = NavSource::AllMusic;
  bool shortcuts_visible_ = true;
};

}  // namespace bh::ui
