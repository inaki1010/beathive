#include "ui/folder_watcher.hpp"

#include <QSet>

#include "ui/qt_util.hpp"

namespace bh::ui {

namespace fs = std::filesystem;

FolderWatcher::FolderWatcher(QObject* parent) : QObject(parent) {
  settle_.setSingleShot(true);
  settle_.setInterval(3000);
  connect(&settle_, &QTimer::timeout, this, &FolderWatcher::changed);
  connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { settle_.start(); });
}

void FolderWatcher::watch(const std::vector<fs::path>& roots) {
  const quint64 generation = ++generation_;
  lister_ = std::jthread([this, roots, generation](std::stop_token stop) {
    QStringList folders;
    for (const auto& root : roots) {
      std::error_code ec;
      if (!fs::is_directory(root, ec)) continue;
      folders << from_path(root);
      for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
           !ec && it != fs::recursive_directory_iterator() && folders.size() < kMaxFolders; it.increment(ec)) {
        if (stop.stop_requested()) return;
        std::error_code type;
        if (!it->is_directory(type)) continue;
        const QString name = from_path(it->path().filename());
        if (name.startsWith('.')) it.disable_recursion_pending();
        else folders << from_path(it->path());
      }
    }
    QMetaObject::invokeMethod(this, [this, folders, generation] {
      if (generation == generation_) apply(folders);
    }, Qt::QueuedConnection);
  });
}

void FolderWatcher::apply(const QStringList& folders) {
  const QStringList now = watcher_.directories();
  const QSet<QString> want(folders.begin(), folders.end()), have(now.begin(), now.end());
  if (const auto gone = have - want; !gone.isEmpty()) watcher_.removePaths(QStringList(gone.begin(), gone.end()));
  if (const auto added = want - have; !added.isEmpty()) watcher_.addPaths(QStringList(added.begin(), added.end()));
}

}  // namespace bh::ui
