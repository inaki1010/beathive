#pragma once
#include <QDialog>
#include <QTimer>
#include <functional>
#include <vector>

#include "core/model/rules.hpp"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QVBoxLayout;

namespace bh::ui {

class RuleRow;

// Creates or edits a smart playlist: rules over the library, an order and an optional limit.
class SmartPlaylistDialog : public QDialog {
  Q_OBJECT
 public:
  // Describes what a spec currently matches ("42 tracks · 2 h 51 min"), shown live.
  using Preview = std::function<QString(const AutoPlaylistSpec&)>;
  SmartPlaylistDialog(Preview preview, QWidget* parent = nullptr);          // new
  SmartPlaylistDialog(const QString& name, const AutoPlaylistSpec& spec, Preview preview, QWidget* parent = nullptr);

  QString name() const;
  AutoPlaylistSpec spec() const;

  struct Template {
    QString name;
    AutoPlaylistSpec spec;
  };
  static std::vector<Template> templates();

 private:
  void load(const AutoPlaylistSpec& spec);
  RuleRow* add_row(const Condition& c);
  void changed();

  Preview preview_;
  QLineEdit* name_;
  QComboBox *match_, *sort_, *order_;
  QVBoxLayout* rows_layout_;
  std::vector<RuleRow*> rows_;
  std::vector<RuleGroup> nested_;  // groups this editor can't show, kept as they are
  QLabel* nested_note_;
  QCheckBox* limited_;
  QSpinBox* limit_;
  QLabel* result_;
  QPushButton* save_;
  QTimer timer_;
};

}  // namespace bh::ui
