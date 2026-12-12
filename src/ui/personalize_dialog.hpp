#pragma once
#include <QColor>
#include <QDialog>
#include <vector>

#include "ui/theme.hpp"

class QButtonGroup;
class QCheckBox;
class QLabel;
class QSlider;

namespace bh::ui {
class Swatch;
}

namespace bh::ui {

// Everything the Personalize window controls. Saved under view/ in the settings.
struct Personalization {
  ThemeKind theme = ThemeKind::Dark;
  QColor accent;  // invalid: the theme's own (honey) accent
  int cover_size = 168;
  bool compact_covers = false;
  bool cover_titles = true;
  bool library_shortcuts = true;
  bool sidebar_playlists = false;  // the Playlists section in the left sidebar
  bool hide_featured_artists = false;  // only list artists credited with an album of their own
  enum class StageLayout { Lyrics, CoverAndLyrics, CoverOnly };
  StageLayout stage_layout = StageLayout::Lyrics;  // Now Playing
  bool stage_controls = true;       // Now Playing: transport controls while fullscreen
  friend bool operator==(const Personalization&, const Personalization&) = default;
};

// The named accent colours offered as swatches (the first is the default).
struct AccentChoice {
  const char* name;
  QColor color;  // invalid for the default
};
const std::vector<AccentChoice>& accent_choices();

// Changes apply as they are made (changed() fires on every edit); there is nothing to confirm.
class PersonalizeDialog : public QDialog {
  Q_OBJECT
 public:
  explicit PersonalizeDialog(const Personalization& current, QWidget* parent = nullptr);
  const Personalization& value() const { return value_; }

 signals:
  void changed(const Personalization& value);

 private:
  void load(const Personalization& p);  // shows `p` in the controls without emitting
  void edited();
  void pick_custom_accent();

  Personalization value_;
  bool loading_ = false;
  QButtonGroup *theme_group_, *accent_group_;
  QSlider* cover_size_;
  QLabel* cover_size_label_;
  QCheckBox *compact_, *titles_, *shortcuts_, *sidebar_playlists_, *hide_featured_, *stage_controls_;
  QButtonGroup* stage_layout_;
  Swatch* custom_swatch_;
  QColor custom_color_;  // the last colour picked with the custom swatch
};

}  // namespace bh::ui
