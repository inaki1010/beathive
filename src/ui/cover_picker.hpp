#pragma once
#include <QDialog>
#include <functional>
#include <optional>
#include <vector>

#include "core/library/cover_choices.hpp"
#include "ui/cover_cache.hpp"

class QLabel;
class QListWidget;
class QPushButton;

namespace bh::ui {

// Shows every cover an album or song could use as thumbnails and lets the user pick one,
// add an image of their own, or go back to the cover found by the scan.
class CoverPickerDialog : public QDialog {
  Q_OBJECT
 public:
  // Registers an image file as a candidate (or reports why it can't).
  using AddImage = std::function<std::optional<library::CoverCandidate>(const QString& path, QString& error)>;
  CoverPickerDialog(CoverCache& covers, const QString& what, std::vector<library::CoverCandidate> candidates, ArtId current,
                    bool has_choice, AddImage add_image, QWidget* parent = nullptr);

  ArtId picked() const { return picked_; }       // after Accepted; 0 = back to the scanned cover
  bool use_default() const { return use_default_; }

 private:
  void add_item(const library::CoverCandidate& c);
  void add_image_dialog();
  void update_state();

  CoverCache& covers_;
  AddImage add_image_;
  QListWidget* list_;
  QLabel* empty_;
  QPushButton* use_;
  ArtId picked_;
  bool use_default_ = false;
};

}  // namespace bh::ui
