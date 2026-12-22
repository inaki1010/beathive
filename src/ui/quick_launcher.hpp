#pragma once
#include <QFrame>
#include <functional>
#include <vector>

#include "ui/cover_cache.hpp"
#include "ui/glyphs.hpp"

class QLineEdit;
class QListWidget;

namespace bh::ui {

// Ctrl+K: type to jump to anything (songs, albums, artists, playlists, menu commands). Floats inside
// the window rather than being a popup of its own, whose keyboard focus Wayland makes unreliable.
class QuickLauncher : public QFrame {
  Q_OBJECT
 public:
  struct Entry {
    QString kind;   // "Song", "Album", ...
    QString title;
    QString detail;
    Glyph glyph;  // drawn when there is no cover
    ArtId art;
    std::function<void()> run;
  };
  // What matches the text, best first; called on every keystroke.
  using Search = std::function<std::vector<Entry>(const QString&)>;
  QuickLauncher(CoverCache& covers, Search search, QWidget* parent);

  // How well `text` matches what was typed: 0 = not at all; higher for a prefix, then the start
  // of a word, then anywhere. All typed words must be present.
  static int score(const QString& text, const QString& typed);

 protected:
  bool eventFilter(QObject* watched, QEvent* e) override;

 private:
  void refresh();
  void run_current();
  Search search_;
  std::vector<Entry> entries_;
  QLineEdit* input_;
  QListWidget* list_;
};

}  // namespace bh::ui
