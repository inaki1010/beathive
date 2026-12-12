#include "ui/updater.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>
#include <QVersionNumber>

namespace bh::ui {

namespace {
constexpr auto kLatest = "https://api.github.com/repos/inaki1010/beathive/releases/latest";
constexpr int kCheckEveryMs = 6 * 60 * 60 * 1000;

QNetworkRequest request(const QUrl& url) {
  QNetworkRequest r(url);
  r.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("BeatHive-Updater"));
  r.setRawHeader("Accept", "application/vnd.github+json");
  r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  return r;
}

// What this install's release asset is called, by its ending.
QString asset_suffix() {
#if defined(Q_OS_WIN)
  return QStringLiteral("-windows-x64.zip");
#elif defined(Q_OS_LINUX)
  return QStringLiteral("-x86_64.pkg.tar.zst");
#else
  return {};
#endif
}

QString updates_dir() {
  const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/updates";
  QDir().mkpath(dir);
  return dir;
}
}  // namespace

Updater::Updater(QSettings& settings, QObject* parent) : QObject(parent), settings_(settings) {
  timer_.setInterval(kCheckEveryMs);
  connect(&timer_, &QTimer::timeout, this, [this] { check(false); });
  if (supported() && automatic()) {
    QTimer::singleShot(8000, this, [this] { check(false); });  // let startup and the scan go first
    timer_.start();
  }
}

QString Updater::current_version() { return QStringLiteral(BH_APP_VERSION); }

bool Updater::newer(const QString& candidate, const QString& current) {
  auto parse = [](QString v) {
    if (v.startsWith('v')) v.remove(0, 1);
    return QVersionNumber::fromString(v);
  };
  const auto c = parse(candidate), cur = parse(current);
  return !c.isNull() && !cur.isNull() && QVersionNumber::compare(c, cur) > 0;
}

bool Updater::supported() const {
  if (current_version().isEmpty() || asset_suffix().isEmpty()) return false;
#if defined(Q_OS_LINUX)
  // Only the pacman package: a build run from a source tree has nothing to replace.
  return QCoreApplication::applicationFilePath() == QLatin1String("/usr/bin/beathive") &&
         !QStandardPaths::findExecutable("pacman").isEmpty() && !QStandardPaths::findExecutable("pkexec").isEmpty();
#else
  return true;
#endif
}

bool Updater::automatic() const { return settings_.value("updates/automatic", true).toBool(); }

void Updater::set_automatic(bool on) {
  settings_.setValue("updates/automatic", on);
  if (on && supported()) {
    timer_.start();
    check(false);
  } else {
    timer_.stop();
  }
}

void Updater::check(bool user_asked) {
  if (!supported()) {
    if (user_asked)
      emit failed(current_version().isEmpty() ? tr("This is a development build; it doesn't update itself.")
                                              : tr("This copy of BeatHive can't update itself. Get new versions from GitHub."),
                  true);
    return;
  }
  if (busy_) return;
  if (ready()) {
    emit updateReady(ready_version_);
    return;
  }
  busy_ = true;
  emit checking();
  auto* reply = network_.get(request(QUrl(kLatest)));
  connect(reply, &QNetworkReply::finished, this, [this, reply, user_asked] {
    reply->deleteLater();
    busy_ = false;
    if (reply->error() != QNetworkReply::NoError) return emit failed(tr("Couldn't check for updates: %1").arg(reply->errorString()), user_asked);
    const auto release = QJsonDocument::fromJson(reply->readAll()).object();
    const QString tag = release.value("tag_name").toString();
    if (!newer(tag, current_version())) {
      if (user_asked) emit upToDate();
      return;
    }
    for (const auto& a : release.value("assets").toArray()) {
      const auto asset = a.toObject();
      const QString name = asset.value("name").toString();
      if (name.endsWith(asset_suffix()))
        return download(tag.startsWith('v') ? tag.mid(1) : tag, asset.value("browser_download_url").toString(), name, user_asked);
    }
    if (user_asked) emit failed(tr("BeatHive %1 is out, but there is no download for this system yet.").arg(tag), true);
  });
}

void Updater::download(const QString& version, const QString& url, const QString& name, bool user_asked) {
  const QString path = updates_dir() + "/" + name;
  if (QFileInfo::exists(path) && QFileInfo(path).size() > 0) {  // fetched earlier
    package_ = path;
    ready_version_ = version;
    emit updateReady(version);
    return;
  }
  busy_ = true;
  emit downloading(version);
  auto* file = new QSaveFile(path, this);
  if (!file->open(QIODevice::WriteOnly)) {
    busy_ = false;
    file->deleteLater();
    return emit failed(tr("Couldn't save the update: %1").arg(file->errorString()), user_asked);
  }
  auto* reply = network_.get(request(QUrl(url)));
  connect(reply, &QNetworkReply::readyRead, this, [reply, file] { file->write(reply->readAll()); });
  connect(reply, &QNetworkReply::finished, this, [this, reply, file, path, version, user_asked] {
    reply->deleteLater();
    file->deleteLater();
    busy_ = false;
    file->write(reply->readAll());
    if (reply->error() != QNetworkReply::NoError || !file->commit()) {
      file->cancelWriting();
      return emit failed(tr("Couldn't download the update: %1").arg(reply->errorString()), user_asked);
    }
    package_ = path;
    ready_version_ = version;
    emit updateReady(version);
  });
}

bool Updater::needs_password() const {
#if defined(Q_OS_LINUX)
  return !QStandardPaths::findExecutable("sudo").isEmpty();
#else
  return false;
#endif
}

void Updater::install(QString password) {
  if (!ready() || installing_) return;
  installing_ = true;
  auto done = [this](bool ok, const QString& error, bool wrong_password) {
    installing_ = false;
    emit installFinished(ok, error, wrong_password);
  };
#if defined(Q_OS_LINUX)
  auto* proc = new QProcess(this);
  const bool sudo = needs_password();
  if (sudo) {
    // -k: never reuse a cached sudo ticket silently; -p '': no prompt text in the output.
    proc->start(QStringLiteral("sudo"), {"-S", "-k", "-p", "", "pacman", "-U", "--noconfirm", package_});
    proc->write(password.toUtf8() + '\n');
    proc->closeWriteChannel();
  } else {
    proc->start(QStringLiteral("pkexec"), {"pacman", "-U", "--noconfirm", package_});
  }
  password.fill(QChar(0));
  connect(proc, &QProcess::errorOccurred, this, [proc, done](QProcess::ProcessError e) {
    if (e != QProcess::FailedToStart) return;
    proc->deleteLater();
    done(false, tr("Couldn't start the installer."), false);
  });
  connect(proc, &QProcess::finished, this, [this, proc, done, sudo](int code, QProcess::ExitStatus status) {
    proc->deleteLater();
    const QString err = QString::fromLocal8Bit(proc->readAllStandardError()).trimmed();
    if (status == QProcess::NormalExit && code == 0) {
      QFile::remove(package_);
      // Start the new version a moment after this one has quit.
      QProcess::startDetached(QStringLiteral("/bin/sh"), {"-c", "sleep 1; exec /usr/bin/beathive"});
      return done(true, {}, false);
    }
    const bool wrong = sudo && (err.contains("incorrect password", Qt::CaseInsensitive) ||
                                err.contains("try again", Qt::CaseInsensitive) ||
                                err.contains("no password was provided", Qt::CaseInsensitive));
    if (wrong) return done(false, tr("That password wasn't accepted."), true);
    if (!sudo && (code == 126 || code == 127)) return done(false, tr("The update was cancelled."), false);
    done(false, tr("Installing the update failed:\n%1").arg(err.isEmpty() ? tr("exit code %1").arg(code) : err), false);
  });
#elif defined(Q_OS_WIN)
  (void)password;
  // Unzip next to the package (tar.exe ships with Windows 10+), then hand over to a script that
  // waits for us to exit, copies the new files over this install and starts it again.
  const QString work = updates_dir() + "/unpacked";
  QDir(work).removeRecursively();
  QDir().mkpath(work);
  QProcess tar;
  tar.start(QStringLiteral("tar"), {QStringLiteral("-xf"), QDir::toNativeSeparators(package_), QStringLiteral("-C"), QDir::toNativeSeparators(work)});
  tar.waitForFinished(-1);
  QString source;
  for (const auto& entry : QDir(work).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
    if (QFileInfo::exists(entry.absoluteFilePath() + "/beathive.exe")) source = entry.absoluteFilePath();
  if (tar.exitCode() != 0 || source.isEmpty()) {
    QFile::remove(package_);
    package_.clear();
    return done(false, tr("The downloaded update could not be unpacked."), false);
  }
  const QString app_dir = QCoreApplication::applicationDirPath();
  const QString pid = QString::number(QCoreApplication::applicationPid());
  const QString script = updates_dir() + "/apply-update.cmd";
  QFile f(script);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return done(false, f.errorString(), false);
  QTextStream s(&f);
  s << "@echo off\r\n"
    << ":wait\r\n"
    << "tasklist /FI \"PID eq " << pid << "\" | find \"" << pid << "\" >nul && (timeout /t 1 /nobreak >nul & goto wait)\r\n"
    << "robocopy \"" << QDir::toNativeSeparators(source) << "\" \"" << QDir::toNativeSeparators(app_dir)
    << "\" /E /NFL /NDL /NJH /NJS /NP >nul\r\n"
    << "del \"" << QDir::toNativeSeparators(package_) << "\"\r\n"
    << "start \"\" \"" << QDir::toNativeSeparators(app_dir + "/beathive.exe") << "\"\r\n";
  f.close();
  const bool started = QProcess::startDetached(QStringLiteral("cmd.exe"), {QStringLiteral("/c"), QDir::toNativeSeparators(script)});
  done(started, started ? QString() : tr("Couldn't start the updater script."), false);
#else
  (void)password;
  done(false, tr("Updating isn't supported on this system."), false);
#endif
}

}  // namespace bh::ui
