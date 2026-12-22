#pragma once
#include <QFileSystemWatcher>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <filesystem>
#include <thread>
#include <vector>

namespace bh::ui {

// Notices music being added to, removed from or renamed in the library folders. Reports once
// things have been quiet for a moment, so copying an album is one change and not twelve.
class FolderWatcher : public QObject {
  Q_OBJECT
 public:
  // Systems limit how many folders can be watched; past this many the rest wait for a rescan.
  static constexpr int kMaxFolders = 8000;
  explicit FolderWatcher(QObject* parent = nullptr);
  // Replaces the watched trees. Lists their subfolders in the background.
  void watch(const std::vector<std::filesystem::path>& roots);
  void set_quiet_time(int ms) { settle_.setInterval(ms); }
  int watched() const { return static_cast<int>(watcher_.directories().size()); }

 signals:
  void changed();

 private:
  void apply(const QStringList& folders);
  QFileSystemWatcher watcher_;
  QTimer settle_;
  quint64 generation_ = 0;
  std::jthread lister_;  // last: joined before the rest goes away
};

}  // namespace bh::ui
