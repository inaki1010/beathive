#pragma once
#include <QDialog>

class QCheckBox;
class QSpinBox;
class QLabel;
class QPushButton;
class QStackedWidget;

namespace bh::ui {

class LastFmScrobbler;

// Tools ▸ Last.fm: connect an account (one click, approved in the browser), then choose whether
// to scrobble. Follows the scrobbler's state live, so approving in the browser updates it.
class LastFmDialog : public QDialog {
  Q_OBJECT
 public:
  explicit LastFmDialog(LastFmScrobbler& lastfm, QWidget* parent = nullptr);

 signals:
  void scrobblingToggled(bool on);

 private:
  void refresh();
  LastFmScrobbler& lastfm_;
  QStackedWidget* pages_;
  QWidget *connect_page_, *waiting_page_, *connected_page_, *unavailable_page_;
  QLabel *avatar_, *account_, *error_, *waiting_link_;
  QPushButton* profile_;
  QCheckBox *scrobble_, *hearts_, *by_percent_, *by_time_;
  QSpinBox *percent_, *minutes_;
  QWidget* rule_box_;
};

}  // namespace bh::ui
