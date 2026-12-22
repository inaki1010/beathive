// The parts of MainWindow around the library views: Home, stats, quick jump, smart playlists,
// playback options, the saved session and the mini player.
#include <QActionGroup>
#include <QDate>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTableView>
#include <algorithm>
#include <random>

#include "core/db/playlist_repo.hpp"
#include "core/db/query.hpp"
#include "core/db/stats.hpp"
#include "core/db/track_repo.hpp"
#include "core/util/text.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_util.hpp"
#include "ui/smart_playlist_dialog.hpp"
#include "ui/stats_dialog.hpp"
#include "ui/theme.hpp"

namespace bh::ui {

using namespace std::chrono_literals;
using playback::PlayState;

namespace {

Timestamp now_ts() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }
float slider_gain(int percent) { return static_cast<float>(percent * percent) / 10'000.0f; }  // as in main_window.cpp
QString songs_text(std::size_t n) { return n == 1 ? QObject::tr("1 song") : QObject::tr("%1 songs").arg(n); }
std::string album_id(const std::string& artist, const std::string& album) { return text::to_lower(artist + '\x1f' + album); }

}  // namespace

// ------------------------------------------------------------------------ Home

void MainWindow::reload_home() {
  if (!home_stale_) return;
  home_stale_ = false;
  constexpr std::size_t kShelf = 20;
  constexpr std::int64_t kDay = 86'400;
  const std::int64_t now = now_ts().time_since_epoch().count();
  db::Query q(app_.db);
  auto found = q.albums({});
  const std::vector<AlbumSummary> all = found ? std::move(*found) : std::vector<AlbumSummary>{};
  home_empty_ = all.empty();
  std::vector<AlbumSummary> albums;
  for (const auto& a : all)
    if (!a.key.album.empty()) albums.push_back(a);

  auto pick = [&](HomeView::Row row, auto keep, auto before) {
    std::vector<AlbumSummary> v;
    std::copy_if(albums.begin(), albums.end(), std::back_inserter(v), keep);
    std::stable_sort(v.begin(), v.end(), before);
    if (v.size() > kShelf) v.resize(kShelf);
    home_albums_[row] = std::move(v);
  };
  pick(HomeView::Recent, [](auto& a) { return a.last_played_unix > 0; },
       [](auto& a, auto& b) { return a.last_played_unix > b.last_played_unix; });
  pick(HomeView::Fresh, [](auto&) { return true; }, [](auto& a, auto& b) { return a.added_unix > b.added_unix; });
  pick(HomeView::Forgotten, [&](auto& a) { return (a.plays >= 3 || a.loved > 0) && a.last_played_unix < now - 60 * kDay; },
       [](auto& a, auto& b) { return a.plays + 5 * a.loved > b.plays + 5 * b.loved; });

  home_albums_[HomeView::OnRepeat].clear();
  if (auto month = db::listening_stats(app_.db, now_ts() - std::chrono::days{30}, now_ts() + 1s, static_cast<int>(kShelf))) {
    std::map<std::string, const AlbumSummary*> by_id;
    for (const auto& a : albums) by_id.emplace(album_id(a.key.album_artist, a.key.album), &a);
    for (const auto& top : month->top_albums)
      if (auto it = by_id.find(album_id(top.detail, top.name)); it != by_id.end() && top.plays >= 3)
        home_albums_[HomeView::OnRepeat].push_back(*it->second);
  }
  // Albums hardly touched so far; the same ones all day, so they can be come back to.
  std::vector<AlbumSummary> surprise;
  std::copy_if(albums.begin(), albums.end(), std::back_inserter(surprise), [](auto& a) { return a.plays < a.track_count; });
  std::shuffle(surprise.begin(), surprise.end(), std::mt19937(static_cast<unsigned>(QDate::currentDate().toJulianDay())));
  if (surprise.size() > kShelf) surprise.resize(kShelf);
  home_albums_[HomeView::Surprise] = std::move(surprise);

  for (int r = HomeView::Recent; r < HomeView::RowCount; ++r) {
    std::vector<TileItem> tiles;
    for (const auto& a : home_albums_[r]) tiles.push_back(album_item(a));
    home_->set_row(static_cast<HomeView::Row>(r), std::move(tiles));
  }

  mixes_.clear();
  auto add_mix = [&](const QString& title, const QString& note, std::vector<Condition> rules, std::size_t at_least) {
    AutoPlaylistSpec spec;
    spec.root.conditions = std::move(rules);
    spec.sort = SortField::Random;
    spec.limit = 60;
    if (auto ids = q.resolve(spec, now_ts()); ids && ids->size() >= at_least) mixes_.push_back({title, note, std::move(*ids)});
  };
  using F = RuleField;
  using O = RuleOp;
  const auto n = [](std::int64_t v) { return std::variant<std::string, std::int64_t>(v); };
  add_mix(tr("Hearts"), tr("Songs you hearted"), {{F::Loved, O::Equal, n(1)}}, 5);
  add_mix(tr("Rediscover"), tr("Played before, not lately"), {{F::PlayCount, O::Greater, n(0)}, {F::LastPlayed, O::NotInLastDays, n(45)}}, 10);
  add_mix(tr("Never Played"), tr("Give these a chance"), {{F::PlayCount, O::Equal, n(0)}}, 10);
  if (auto genres = q.genre_overview({})) {
    std::stable_sort(genres->begin(), genres->end(), [](auto& a, auto& b) { return a.track_count > b.track_count; });
    for (std::size_t i = 0; i < genres->size() && i < 5; ++i)
      add_mix(tr("%1 Mix").arg(qs((*genres)[i].name)), tr("From %1 songs").arg((*genres)[i].track_count),
              {{F::Genre, O::Is, (*genres)[i].name}}, 10);
  }
  std::vector<TileItem> cards;
  for (const auto& m : mixes_) {
    TileItem card;
    card.title = m.title;
    card.subtitle = m.note;
    for (std::size_t i = 0; i < m.tracks.size() && card.mosaic.size() < 3; ++i)
      if (const Track* t = cache_.get(m.tracks[i]); t && t->art && std::find(card.mosaic.begin(), card.mosaic.end(), t->art) == card.mosaic.end())
        card.mosaic.push_back(t->art);
    if (!card.mosaic.empty()) card.art = card.mosaic.front();
    cards.push_back(std::move(card));
  }
  home_->set_row(HomeView::Mixes, std::move(cards));

  std::int64_t songs = 0;
  if (auto s = q.summary({})) songs = s->track_count;
  QString summary = tr("%1 in your library").arg(songs_text(static_cast<std::size_t>(songs)));
  if (auto week = db::listening_stats(app_.db, now_ts() - std::chrono::days{7}, now_ts() + 1s, 1); week && week->plays > 0) {
    summary = tr("%1 of music this week").arg(listening_time(week->time)) + " · " +
              (week->plays == 1 ? tr("1 play") : tr("%1 plays").arg(week->plays));
    if (week->streak_days > 1) summary += " · " + tr("%1 days in a row").arg(week->streak_days);
  }
  home_->set_summary(summary);
  if (!library_.scanning()) status_label_->setText(QString("%1 · %2").arg(albums.size() == 1 ? tr("1 album") : tr("%1 albums").arg(albums.size()), songs_text(static_cast<std::size_t>(songs))));
}

void MainWindow::home_action(int row, int index, bool play) {
  const auto at = static_cast<std::size_t>(index);
  if (row == HomeView::Mixes) {
    if (at < mixes_.size()) play_ids(std::vector<TrackId>(mixes_[at].tracks), 0);
    return;
  }
  if (at >= home_albums_[row].size()) return;
  const AlbumKey key = home_albums_[row][at].key;
  if (play) play_ids(whole_album_ids(key), 0);
  else show_album(key);
}

void MainWindow::shuffle_all() {
  auto ids = db::Query(app_.db).tracks({}, {SortField::Artist, false});
  if (!ids || ids->empty()) return;
  app_.controller.set_shuffle(true);
  play_ids(*ids, static_cast<int>(QRandomGenerator::global()->bounded(static_cast<quint32>(ids->size()))));
}

std::vector<TrackId> MainWindow::whole_album_ids(const AlbumKey& key) {
  db::TrackFilter f;
  f.album_artist = key.album_artist;
  f.album = key.album;
  auto ids = db::Query(app_.db).tracks(f, {SortField::Album, false});
  return ids ? std::move(*ids) : std::vector<TrackId>{};
}

void MainWindow::show_album(const AlbumKey& key) {
  {
    const QSignalBlocker quiet(nav_);
    nav_->select(NavSource::AllMusic);
  }
  if (!search_->text().isEmpty()) {
    search_->clear();
    search_timer_.stop();
  }
  reload_all();  // the sidebar and search have changed
  if (view_selector_->mode() != ViewMode::Covers) view_selector_->set_mode(ViewMode::Covers);
  for (std::size_t i = 0; i < albums_.size(); ++i)
    if (albums_[i].key == key) {
      albums_grid_->set_expanded(static_cast<int>(i));
      albums_grid_->setFocus();
      return;
    }
}

void MainWindow::show_artist(const std::string& name) {
  if (!search_->text().isEmpty()) {
    search_->clear();
    search_timer_.stop();
    reload_all();
  }
  if (!nav_->select_artist(name)) search_->setText(qs(name));  // not listed (hidden as a featured artist)
}

void MainWindow::stats_dialog() {
  auto* dialog = new StatsDialog(app_.db, covers_, this);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  connect(dialog, &StatsDialog::play_requested, this, [this](StatsDialog::Kind kind, const db::ListeningStats::Top& item) {
    if (kind == StatsDialog::Kind::Song) return play_ids({item.track}, 0);
    if (kind == StatsDialog::Kind::Album) return play_ids(whole_album_ids({item.detail, item.name}), 0);
    db::TrackFilter f;
    f.artists = {item.name};
    if (auto ids = db::Query(app_.db).tracks(f, {SortField::PlayCount, true})) play_ids(*ids, 0);
  });
  dialog->show();
}

// ------------------------------------------------------------------ quick jump

void MainWindow::quick_launcher() {
  if (auto* open = findChild<QuickLauncher*>()) {
    open->close();  // the shortcut toggles it
    return;
  }
  db::Query q(app_.db);
  auto albums = q.albums({});
  auto artists = q.artists({});
  auto art = q.artist_art({});
  new QuickLauncher(  // shows itself, and is deleted when it closes
      covers_,
      [this, albums = albums ? std::move(*albums) : std::vector<AlbumSummary>{},
       artists = artists ? std::move(*artists) : std::vector<ArtistSummary>{},
       art = art ? std::move(*art) : std::map<std::string, ArtId>{}](const QString& typed) { return launcher_entries(typed, albums, artists, art); },
      this);
}

std::vector<QuickLauncher::Entry> MainWindow::launcher_entries(const QString& typed, const std::vector<AlbumSummary>& albums,
                                                               const std::vector<ArtistSummary>& artists,
                                                               const std::map<std::string, ArtId>& artist_art) {
  struct Scored {
    int score;
    QuickLauncher::Entry entry;
  };
  std::vector<Scored> out;
  constexpr std::size_t kPerKind = 6;
  // Keeps the best few of what was added since `from`, so no kind crowds out the others.
  auto trim = [&](std::size_t from) {
    std::stable_sort(out.begin() + static_cast<std::ptrdiff_t>(from), out.end(), [](auto& a, auto& b) { return a.score > b.score; });
    if (out.size() > from + kPerKind) out.erase(out.begin() + static_cast<std::ptrdiff_t>(from + kPerKind), out.end());
  };

  if (!typed.isEmpty()) {
    for (const auto& a : artists)
      if (const int s = QuickLauncher::score(qs(a.name), typed)) {
        auto it = artist_art.find(text::to_lower(a.name));
        out.push_back({s + 8, {tr("Artist"), qs(a.name), songs_text(static_cast<std::size_t>(a.track_count)), Glyph::Note,
                               it == artist_art.end() ? ArtId{} : it->second, [this, name = a.name] { show_artist(name); }}});
      }
    trim(0);
    std::size_t from = out.size();
    for (const auto& a : albums) {
      if (a.key.album.empty()) continue;
      const QString title = qs(a.key.album), by = qs(a.key.album_artist);
      int s = QuickLauncher::score(title, typed);
      if (!s) s = QuickLauncher::score(title + ' ' + by, typed) / 2;  // "hail radiohead"
      if (s) out.push_back({s + 4, {tr("Album"), title, album_item(a).subtitle, Glyph::Note, a.art, [this, key = a.key] { show_album(key); }}});
    }
    trim(from);
    from = out.size();
    db::TrackFilter f;
    f.search = stdstr(typed);
    if (auto ids = db::fts_query(f.search).empty() ? Result<std::vector<TrackId>>{} : db::Query(app_.db).tracks(f, {SortField::PlayCount, true}, 60))
      for (TrackId id : *ids) {
        const Track* t = cache_.get(id);
        if (!t) continue;
        const QString title = t->tags.title.empty() ? from_path(t->file.path.stem()) : qs(t->tags.title);
        const int s = QuickLauncher::score(title, typed);
        out.push_back({s ? s : 15, {tr("Song"), title, QString("%1 · %2").arg(qs(t->tags.artist_display()), qs(t->tags.album)), Glyph::Note, t->art,
                                    [this, id, key = album_key_of(*t)] {
                                      auto tracks = key.album.empty() ? std::vector<TrackId>{id} : whole_album_ids(key);
                                      const auto at = std::find(tracks.begin(), tracks.end(), id);
                                      play_ids(tracks, at == tracks.end() ? 0 : static_cast<int>(at - tracks.begin()));
                                    }}});
      }
    trim(from);
  }

  std::size_t from = out.size();
  for (const auto& p : playlists_)
    if (const int s = typed.isEmpty() ? 1 : QuickLauncher::score(qs(p.name), typed))
      out.push_back({s + 6, {tr("Playlist"), qs(p.name), p.kind == PlaylistKind::Auto ? tr("Smart playlist") : QString(),
                             p.kind == PlaylistKind::Auto ? Glyph::Sparkle : Glyph::Queue, {}, [this, id = p.id] { open_playlist(id); }}});
  trim(from);

  // Every menu command, by its name and path ("Playback ▸ Crossfade ▸ 4 seconds").
  from = out.size();
  auto walk = [&](auto& self, QMenu* menu, const QString& path) -> void {
    for (auto* a : menu->actions()) {
      const QString name = QString(a->text()).remove('&').remove(QChar(0x2026));
      if (a->isSeparator() || !a->isEnabled() || name.isEmpty()) continue;
      if (a->menu()) {
        self(self, a->menu(), path + QString::fromUtf8(" ▸ ") + name);
        continue;
      }
      if (typed.isEmpty() && (a->shortcut().isEmpty() || path == QLatin1String("File"))) continue;  // a few to start from
      const int s = typed.isEmpty() ? 1 : QuickLauncher::score(name, typed) ? QuickLauncher::score(name, typed) : QuickLauncher::score(path + ' ' + name, typed) / 3;
      if (s) out.push_back({s, {a->shortcut().isEmpty() ? tr("Command") : a->shortcut().toString(QKeySequence::NativeText), name, path, Glyph::Forward, {},
                                [act = QPointer<QAction>(a)] { if (act) act->trigger(); }}});
    }
  };
  for (auto* top : menuBar()->actions())
    if (top->menu()) walk(walk, top->menu(), QString(top->text()).remove('&'));
  if (!typed.isEmpty()) trim(from);
  if (!typed.isEmpty()) std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.score > b.score; });

  std::vector<QuickLauncher::Entry> entries;
  for (auto& s : out) entries.push_back(std::move(s.entry));
  return entries;
}

// ------------------------------------------------------------- smart playlists

QString MainWindow::describe_matches(const AutoPlaylistSpec& spec) {
  auto ids = db::Query(app_.db).resolve(spec, now_ts());
  if (!ids) return qs(ids.error().message);
  if (ids->empty()) return tr("Nothing matches yet");
  std::chrono::milliseconds total{0};
  if (ids->size() <= 2000)
    for (TrackId id : *ids)
      if (const Track* t = cache_.get(id)) total += t->audio.duration;
  return songs_text(ids->size()) + (total.count() ? " · " + listening_time(total) : QString());
}

void MainWindow::new_smart_playlist() {
  SmartPlaylistDialog dialog([this](const AutoPlaylistSpec& s) { return describe_matches(s); }, this);
  if (dialog.exec() != QDialog::Accepted) return;
  auto id = db::PlaylistRepo(app_.db).create_auto(stdstr(dialog.name()), dialog.spec());
  if (!id) {
    QMessageBox::warning(this, tr("New Smart Playlist"), qs(id.error().message));
    return;
  }
  reload_playlists();
  open_playlist(*id);
}

void MainWindow::edit_smart_playlist(PlaylistId id) {
  db::PlaylistRepo repo(app_.db);
  auto pl = repo.get(id);
  if (!pl || !*pl || !(*pl)->rules) return;
  SmartPlaylistDialog dialog(qs((*pl)->name), *(*pl)->rules, [this](const AutoPlaylistSpec& s) { return describe_matches(s); }, this);
  if (dialog.exec() != QDialog::Accepted) return;
  auto saved = repo.set_rules(id, dialog.spec());
  if (saved) saved = repo.rename(id, stdstr(dialog.name()));
  if (!saved) QMessageBox::warning(this, tr("Edit Smart Playlist"), qs(saved.error().message));
  reload_playlists();
  if (current_playlist() == id) reload_tracks();
}

// ------------------------------------------------------------ playback options

void MainWindow::build_playback_options(QMenu* menu) {
  auto* fade = menu->addMenu(tr("&Crossfade"));
  auto* lengths = new QActionGroup(this);
  const int current = settings_.value("playback/crossfade", 0).toInt();
  app_.engine.set_crossfade(std::chrono::seconds{current});
  for (int s : {0, 2, 4, 6, 8, 12}) {
    auto* a = fade->addAction(s ? tr("%1 seconds").arg(s) : tr("&Off (gapless)"));
    a->setCheckable(true);
    a->setChecked(s == current);
    lengths->addAction(a);
    connect(a, &QAction::triggered, this, [this, s] {
      settings_.setValue("playback/crossfade", s);
      app_.engine.set_crossfade(std::chrono::seconds{s});
    });
  }
  fade->addSeparator();
  fade->addAction(tr("Songs of one album always stay gapless"))->setEnabled(false);

  auto* output = menu->addMenu(tr("&Output Device"));
  if (const auto id = settings_.value("playback/output_device").toString(); !id.isEmpty()) app_.engine.set_output_device(stdstr(id));
  connect(output, &QMenu::aboutToShow, this, [this, output] { fill_output_menu(output); });
  output->addAction(tr("System default"));  // so the menu isn't empty before it is first opened

  auto* sleep = menu->addMenu(tr("S&leep Timer"));
  auto* sleeps = new QActionGroup(this);
  for (int m : {0, 15, 30, 45, 60, 90}) {
    auto* a = sleep->addAction(m ? tr("In %1 minutes").arg(m) : tr("&Off"));
    a->setCheckable(true);
    a->setChecked(m == 0);
    sleeps->addAction(a);
    sleep_actions_.emplace_back(m, a);
    connect(a, &QAction::triggered, this, [this, m] { set_sleep(m); });
  }
  sleep->addSeparator();
  stop_after_action_ = sleep->addAction(tr("&Stop After This Song"));
  stop_after_action_->setCheckable(true);
  connect(stop_after_action_, &QAction::triggered, this, [this](bool on) { app_.controller.set_stop_after_current(on); });
  sleep_button_ = new QPushButton(this);
  sleep_button_->setObjectName("flat");
  sleep_button_->setToolTip(tr("Turn the sleep timer off"));
  sleep_button_->setCursor(Qt::PointingHandCursor);
  sleep_button_->hide();
  statusBar()->addPermanentWidget(sleep_button_);
  connect(sleep_button_, &QPushButton::clicked, this, [this] { set_sleep(0); });
  connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, [this] { sleep_button_->setIcon(glyph_icon(Glyph::Moon, theme().dim)); });
  sleep_button_->setIcon(glyph_icon(Glyph::Moon, theme().dim));

  menu->addSeparator();
  auto* endless = menu->addAction(tr("&Keep Playing Similar Songs"));
  endless->setCheckable(true);
  endless->setToolTip(tr("When the queue reaches its last song, add songs like it"));
  endless_ = settings_.value("playback/endless", false).toBool();
  endless->setChecked(endless_);
  connect(endless, &QAction::toggled, this, [this](bool on) {
    endless_ = on;
    settings_.setValue("playback/endless", on);
    if (on) keep_playing(app_.controller.snapshot());
  });
  auto* resume = menu->addAction(tr("&Remember the Queue Between Sessions"));
  resume->setCheckable(true);
  resume->setChecked(settings_.value("playback/resume_session", true).toBool());
  connect(resume, &QAction::toggled, this, [this](bool on) { settings_.setValue("playback/resume_session", on); });
}

void MainWindow::fill_output_menu(QMenu* menu) {
  menu->clear();
  const std::string chosen = stdstr(settings_.value("playback/output_device").toString());
  bool found = chosen.empty();
  auto add = [&](const QString& name, const std::string& id) {
    auto* a = menu->addAction(QString(name).replace('&', "&&"));
    a->setCheckable(true);
    a->setChecked(id == chosen);
    connect(a, &QAction::triggered, this, [this, id] {
      settings_.setValue("playback/output_device", qs(id));
      app_.engine.set_output_device(id);
    });
  };
  add(tr("System default"), {});
  menu->addSeparator();
  for (const auto& d : app_.engine.devices()) {
    if (d.id.empty()) continue;
    add(qs(d.name), d.id);
    found |= d.id == chosen;
  }
  if (!found) menu->addAction(tr("The chosen device isn't connected; using the default"))->setEnabled(false);
}

void MainWindow::set_sleep(int minutes) {
  if (sleep_at_) app_.engine.set_volume(slider_gain(transport_->volume_percent()));  // may have been fading
  sleep_at_.reset();
  if (minutes > 0) sleep_at_ = std::chrono::steady_clock::now() + std::chrono::minutes{minutes};
  for (auto& [m, a] : sleep_actions_) a->setChecked(m == minutes);
  sleep_button_->setVisible(sleep_at_.has_value());
  sleep_tick();
}

// Fades out over the last seconds, then pauses, so the queue is still there in the morning.
void MainWindow::sleep_tick() {
  if (!sleep_at_) return;
  constexpr auto kFade = 15'000ms;
  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(*sleep_at_ - std::chrono::steady_clock::now());
  if (left <= 0ms) {
    if (app_.engine.state() == PlayState::Playing) app_.controller.toggle_pause();
    return set_sleep(0);
  }
  if (left < kFade)
    app_.engine.set_volume(slider_gain(transport_->volume_percent()) * static_cast<float>(left.count()) / static_cast<float>(kFade.count()));
  const auto minutes = std::chrono::ceil<std::chrono::minutes>(left).count();
  const QString text = tr("Sleep in %1 min").arg(minutes);
  if (sleep_button_->text() != text) sleep_button_->setText(text);
}

void MainWindow::start_radio(TrackId seed) {
  auto more = db::Query(app_.db).similar(seed, {}, 40);
  std::vector<TrackId> ids{seed};
  if (more) ids.insert(ids.end(), more->begin(), more->end());
  app_.controller.set_shuffle(false);  // the order is part of the pick
  play_ids(ids, 0);
  if (const Track* t = cache_.get(seed)) statusBar()->showMessage(tr("Playing songs like “%1”").arg(qs(t->tags.title)), 5000);
}

void MainWindow::keep_playing(const playback::QueueSnapshot& snap) {
  if (!endless_ || !snap.now_playing || snap.repeat != RepeatMode::Off || snap.stop_after_current || snap.entries.empty()) return;
  if (snap.entries.back().entry_id != *snap.now_playing) return;
  std::vector<TrackId> queued;
  for (const auto& e : snap.entries) queued.push_back(e.track);
  if (auto more = db::Query(app_.db).similar(snap.entries.back().track, queued, 10); more && !more->empty()) app_.controller.enqueue(*more);
}

void MainWindow::seek_by(std::chrono::milliseconds delta) {
  const auto pos = app_.engine.position();
  if (!pos) return;
  const auto to = std::clamp(pos->position + delta, 0ms, std::max(0ms, pos->duration - 1000ms));
  app_.engine.seek(to);
#ifdef BH_HAS_MPRIS
  if (mpris_) mpris_->notify_seeked(to);
#endif
}

// --------------------------------------------------------------- saved session

void MainWindow::save_session() {
  const QString file = from_path(app_.data_dir / "session.json");
  if (!settings_.value("playback/resume_session", true).toBool()) {
    QFile::remove(file);
    return;
  }
  const auto s = app_.controller.save();
  QJsonArray tracks, order;
  for (auto id : s.tracks) tracks.append(static_cast<qint64>(id.value));
  for (auto i : s.original_order) order.append(static_cast<qint64>(i));
  QJsonObject o{{"tracks", tracks}, {"order", order}, {"position_ms", static_cast<qint64>(s.position.count())},
                {"repeat", static_cast<int>(s.repeat)}, {"shuffle", s.shuffle}};
  if (s.current) o["current"] = static_cast<qint64>(*s.current);
  QSaveFile out(file);
  if (out.open(QIODevice::WriteOnly) && out.write(QJsonDocument(o).toJson(QJsonDocument::Compact)) >= 0) out.commit();
}

void MainWindow::restore_session() {
  if (!settings_.value("playback/resume_session", true).toBool()) return;
  QFile in(from_path(app_.data_dir / "session.json"));
  if (!in.open(QIODevice::ReadOnly)) return;
  const auto o = QJsonDocument::fromJson(in.readAll()).object();
  playback::SavedQueue s;
  for (const auto& v : o["tracks"].toArray()) s.tracks.emplace_back(v.toInteger());
  for (const auto& v : o["order"].toArray())
    if (v.toInteger(-1) >= 0) s.original_order.push_back(static_cast<std::size_t>(v.toInteger()));
  if (o.contains("current") && o["current"].toInteger(-1) >= 0) s.current = static_cast<std::size_t>(o["current"].toInteger());
  s.position = std::chrono::milliseconds{std::max<qint64>(0, o["position_ms"].toInteger())};
  s.repeat = static_cast<RepeatMode>(std::clamp(o["repeat"].toInt(), 0, 2));
  s.shuffle = o["shuffle"].toBool();
  if (s.tracks.empty()) return;
  app_.controller.restore(s);
  // If it was left past the point where it counts as played, it has been counted already.
  if (const auto now = app_.controller.now_playing())
    if (const Track* t = cache_.get(now->track)) {
      if (s.position >= std::min<std::chrono::milliseconds>(t->audio.duration / 2, 240s)) counted_tag_ = now->entry_id;
      if (const auto at = lastfm_.scrobble_point(t->audio.duration); at && s.position >= *at) scrobbled_tag_ = now->entry_id;
    }
}

// ----------------------------------------------------------------- mini player

void MainWindow::enter_mini() {
  if (mini_) return;
  if (stage_dialog_) set_stage_fullscreen(false);
  mini_ = std::make_unique<MiniPlayer>();
  auto& ctl = app_.controller;
  connect(mini_.get(), &MiniPlayer::previousClicked, this, [&ctl] { ctl.previous(); });
  connect(mini_.get(), &MiniPlayer::playPauseClicked, this, [&ctl] { ctl.toggle_pause(); });
  connect(mini_.get(), &MiniPlayer::nextClicked, this, [&ctl] { ctl.next(); });
  connect(mini_.get(), &MiniPlayer::seekRequested, this, [this](qint64 ms) { emit transport_->seekRequested(ms); });
  connect(mini_.get(), &MiniPlayer::expandRequested, this, &MainWindow::leave_mini);
  sync_mini(shown_track_ ? cache_.get(shown_track_) : nullptr);
  mini_->show();  // before hiding this one: with no window left, the app would quit
  hide();
}

void MainWindow::leave_mini() {
  if (!mini_) return;
  show();
  raise();
  activateWindow();
  mini_->hide();
  mini_.release()->deleteLater();  // it may be the one asking
}

void MainWindow::sync_mini(const Track* t) {
  if (!mini_) return;
  mini_->set_state(app_.engine.state());
  if (!t) return mini_->set_track({}, {}, {});
  mini_->set_track(t->tags.title.empty() ? from_path(t->file.path.stem()) : qs(t->tags.title), qs(t->tags.artist_display()),
                   covers_.get(t->art, static_cast<int>(mini_->cover_side() * devicePixelRatioF())));
}

// --------------------------------------------------------------------- library

// A few at a time: a big library has far more artists than the cover loader should queue up.
void MainWindow::pump_artist_icons() {
  constexpr int kAtOnce = 48;
  int waiting = 0;
  const int side = static_cast<int>(42 * devicePixelRatioF());
  std::erase_if(artist_icons_wanted_, [&](const auto& wanted) {
    if (waiting >= kAtOnce) return false;
    bool loading = false;
    QPixmap pm = covers_.request(wanted.second, side, &loading);
    if (loading) {
      ++waiting;
      return false;
    }
    if (!pm.isNull()) {
      pm.setDevicePixelRatio(devicePixelRatioF());
      nav_->set_artist_icon(wanted.first, QIcon(pm));
    }
    return true;
  });
}

void MainWindow::reload_in_place() {
  const auto selected = selected_ids();
  const TrackId current = table_->currentIndex().isValid() ? model_.id_at(table_->currentIndex().row()) : TrackId{};
  QScrollBar* bars[] = {table_->verticalScrollBar(), albums_grid_->verticalScrollBar(), album_tracks_view_->verticalScrollBar()};
  int at[3];
  for (int i = 0; i < 3; ++i) at[i] = bars[i]->value();
  artists_stale_ = true;
  reload_all();
  std::unordered_set<std::int64_t> want;
  for (auto id : selected) want.insert(id.value);
  QItemSelection rows;
  for (int r = 0; r < model_.rowCount() && !want.empty(); ++r) {
    const TrackId id = model_.id_at(r);
    if (id == current) table_->selectionModel()->setCurrentIndex(model_.index(r, 0), QItemSelectionModel::NoUpdate);
    if (want.contains(id.value)) rows.select(model_.index(r, 0), model_.index(r, model_.columnCount() - 1));
  }
  if (!rows.isEmpty()) table_->selectionModel()->select(rows, QItemSelectionModel::ClearAndSelect);
  for (int i = 0; i < 3; ++i) bars[i]->setValue(at[i]);
}

void MainWindow::remove_missing() {
  int count = 0;
  if (auto st = app_.db.prepare("SELECT COUNT(*) FROM track WHERE missing = 1"))
    if (auto row = st->step(); row && *row) count = st->i32(0);
  if (count == 0) {
    QMessageBox::information(this, tr("Remove Missing Songs"), tr("Every song in the library was found at the last scan."));
    return;
  }
  if (QMessageBox::question(this, tr("Remove Missing Songs"),
                            tr("%1 were not found at the last scan and are hidden. Remove them for good?\n\n"
                               "Their ratings, hearts, play history and places in playlists are lost. If they are on a drive "
                               "that isn't connected, choose No.").arg(songs_text(static_cast<std::size_t>(count)))) != QMessageBox::Yes)
    return;
  auto removed = db::TrackRepo(app_.db).purge_missing();
  if (!removed) {
    QMessageBox::warning(this, tr("Remove Missing Songs"), qs(removed.error().message));
    return;
  }
  home_stale_ = true;
  reload_in_place();
  statusBar()->showMessage(tr("Removed %1.").arg(songs_text(static_cast<std::size_t>(*removed))), 5000);
}

}  // namespace bh::ui
