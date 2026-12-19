#include "ui/main_window.hpp"

#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QBuffer>
#include <QEventLoop>
#include <QImageReader>
#include <QProgressDialog>
#include <QDir>
#include <QStandardPaths>
#include <QSaveFile>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QInputDialog>
#include <QIcon>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QStatusBar>
#include <QToolBar>
#include <QTreeWidget>
#include <QUrl>
#include <QSignalBlocker>
#include <QTextStream>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <random>
#include <unordered_map>

#include "core/db/folder_repo.hpp"
#include "core/db/playlist_repo.hpp"
#include "core/db/art_repo.hpp"
#include "core/db/cover_repo.hpp"
#include "core/library/cover_choices.hpp"
#include "core/db/track_repo.hpp"
#include "core/tags/tag_io.hpp"
#include "core/util/hash.hpp"
#include "core/util/paths.hpp"
#include "core/util/text.hpp"
#include "ui/cover_picker.hpp"
#include "ui/glyphs.hpp"
#include "ui/item_roles.hpp"
#include "ui/lastfm_dialog.hpp"
#include "ui/library_dialog.hpp"
#include "ui/qt_util.hpp"
#include "ui/theme.hpp"
#include "ui/track_delegate.hpp"

namespace bh::ui {

using namespace std::chrono_literals;
using playback::PlayState;

namespace {

Timestamp now_ts() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

// Volume slider is perceptual: a quadratic curve feels linear to the ear.
float slider_to_gain(int percent) {
  const float v = static_cast<float>(percent) / 100.0f;
  return v * v;
}

constexpr int kRecentLimit = 500;
constexpr int kRatingWidth = TrackDelegate::kRatingWidth;

QString count_text(std::size_t n) { return n == 1 ? QObject::tr("1 track") : QObject::tr("%1 tracks").arg(n); }

}  // namespace

MainWindow::MainWindow(AppServices& app, QSettings& settings, QWidget* parent)
    : QMainWindow(parent),
      app_(app),
      settings_(settings),
      cache_(app.db),
      covers_(app.db),
      model_(cache_),
      queue_model_(cache_),
      bridge_(app.controller),
      library_(app.db_path),
      lastfm_(settings),
      lyrics_(app.data_dir / "lyrics"),
      updater_(settings) {
  setWindowTitle("BeatHive");
  resize(1280, 780);
  build_ui();
  build_menus();
#ifdef BH_HAS_MPRIS
  MprisCallbacks mpris_callbacks;
  mpris_callbacks.play = [this] {
    if (app_.engine.state() == PlayState::Paused) app_.controller.toggle_pause();
    else if (app_.engine.state() == PlayState::Stopped) {
      const auto queue = app_.controller.snapshot();
      if (!queue.entries.empty()) app_.controller.play_entry(queue.entries.front().entry_id);
    }
  };
  mpris_callbacks.pause = [this] { if (app_.engine.state() == PlayState::Playing) app_.controller.toggle_pause(); };
  mpris_callbacks.play_pause = [this] {
    if (app_.engine.state() == PlayState::Stopped) {
      const auto queue = app_.controller.snapshot();
      if (!queue.entries.empty()) app_.controller.play_entry(queue.entries.front().entry_id);
    } else app_.controller.toggle_pause();
  };
  mpris_callbacks.stop = [this] { app_.controller.stop(); };
  mpris_callbacks.next = [this] { app_.controller.next(); };
  mpris_callbacks.previous = [this] { app_.controller.previous(); };
  mpris_callbacks.raise = [this] { showNormal(); raise(); activateWindow(); };
  mpris_callbacks.seek = [this](std::chrono::milliseconds pos) {
    app_.engine.seek(pos);
#ifdef BH_HAS_MPRIS
    if (mpris_) mpris_->notify_seeked(pos);
#endif
  };
  mpris_callbacks.set_volume = [this](double value) {
    const int percent = static_cast<int>(std::lround(std::sqrt(std::clamp(value, 0.0, 1.0)) * 100.0));
    transport_->set_volume_percent(percent);
    app_.engine.set_volume(slider_to_gain(percent));
  };
  mpris_callbacks.set_shuffle = [this](bool on) { app_.controller.set_shuffle(on); };
  mpris_callbacks.set_repeat = [this](RepeatMode mode) { app_.controller.set_repeat(mode); };
  mpris_ = std::make_unique<MprisBridge>(std::move(mpris_callbacks), this);
#endif
  restore_settings();

  reload_timer_.setSingleShot(true);
  reload_timer_.setInterval(0);
  connect(&reload_timer_, &QTimer::timeout, this, &MainWindow::reload_all);
  search_timer_.setSingleShot(true);
  search_timer_.setInterval(150);
  connect(&search_timer_, &QTimer::timeout, this, &MainWindow::reload_all);
  tick_.setInterval(250);
  connect(&tick_, &QTimer::timeout, this, &MainWindow::on_tick);
  tick_.start();

  connect(&bridge_, &PlaybackBridge::changed, this, &MainWindow::sync_playback);
  connect(&lastfm_, &LastFmScrobbler::request_failed, this, [this](const QString& msg) {
    statusBar()->showMessage(msg, 8000);
  });
  connect(&lastfm_, &LastFmScrobbler::authorization_url_ready, this, [](const QUrl& url) {
    QDesktopServices::openUrl(url);
  });
  connect(&lastfm_, &LastFmScrobbler::authorization_finished, this, [this](bool, const QString& msg) {
    statusBar()->showMessage(msg, 8000);
  });
  connect(&bridge_, &PlaybackBridge::skipped, this, [this](qlonglong, const QString& msg) {
    statusBar()->showMessage(tr("Skipped a track: %1").arg(msg), 6000);
  });
  connect(&library_, &LibraryService::scanStarted, this, [this] {
    progress_->setRange(0, 0);
    progress_->show();
    status_label_->setText(tr("Scanning library…"));
  });
  connect(&library_, &LibraryService::scanProgress, this, [this](const QString& what, int done, int total) {
    progress_->setRange(0, total);
    progress_->setValue(done);
    status_label_->setText(tr("Scanning %1…").arg(what));
  });
  connect(&library_, &LibraryService::scanFinished, this, &MainWindow::on_scan_finished);

  reload_all();
  sync_playback();
}

MainWindow::~MainWindow() = default;

// ------------------------------------------------------------------ layout

void MainWindow::build_ui() {
  nav_ = new NavTree(this);

  filter_ = new FilterBrowser(app_.db, this);
  search_ = new QLineEdit(this);
  search_->setObjectName("search_box");
  search_->setPlaceholderText(tr("Search library…  (Ctrl+F)"));

  table_ = new QTableView(this);
  table_->setObjectName("track_table");
  table_->setHorizontalHeader(new TrackHeader(table_));
  table_->setModel(&model_);
  auto* delegate = new TrackDelegate(table_);
  table_->setItemDelegate(delegate);
  table_->setMouseTracking(true);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  table_->setShowGrid(false);
  table_->setWordWrap(false);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  table_->verticalHeader()->hide();
  table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  table_->verticalHeader()->setDefaultSectionSize(kRowHeight);
  table_->setContextMenuPolicy(Qt::CustomContextMenu);
  table_->setDragEnabled(true);
  table_->setDragDropMode(QAbstractItemView::DragDrop);
  table_->setDragDropOverwriteMode(false);
  table_->setDropIndicatorShown(true);
  table_->setDefaultDropAction(Qt::MoveAction);
  table_->setFrameShape(QFrame::NoFrame);
  auto* header = table_->horizontalHeader();
  header->setSectionsMovable(true);
  header->setSectionsClickable(true);
  header->setSortIndicatorShown(true);
  header->setStretchLastSection(false);
  header->setContextMenuPolicy(Qt::CustomContextMenu);
  header->setHighlightSections(false);

  // Sensible first-run layout.
  const int widths[TrackTableModel::ColumnCount] = {44, 220, 150, 170, 120, 100, 66, 66, kRatingWidth, 74, 100, 80, 70};
  for (int c = 0; c < TrackTableModel::ColumnCount; ++c) table_->setColumnWidth(c, widths[c]);
  for (int c : {TrackTableModel::AlbumArtist, TrackTableModel::Genre, TrackTableModel::DateAdded, TrackTableModel::Bitrate, TrackTableModel::Codec})
    table_->setColumnHidden(c, true);
  header->setSectionResizeMode(TrackTableModel::Title, QHeaderView::Stretch);  // soaks up spare width
  header->setSortIndicator(TrackTableModel::Artist, Qt::AscendingOrder);

  empty_state_ = new QWidget(this);  // re-parented over the whole centre pane below
  empty_state_->setObjectName("empty_state");
  empty_state_->setAttribute(Qt::WA_StyledBackground);
  auto* elay = new QVBoxLayout(empty_state_);
  elay->setAlignment(Qt::AlignCenter);
  elay->setSpacing(10);
  auto* mark = new BrandMark(64, empty_state_);
  empty_title_ = new QLabel(empty_state_);
  empty_title_->setObjectName("empty_title");
  empty_hint_ = new QLabel(empty_state_);
  empty_hint_->setObjectName("empty_hint");
  empty_add_ = new QPushButton(tr("Add music folder…"), empty_state_);
  empty_add_->setProperty("accent", true);
  empty_add_->setCursor(Qt::PointingHandCursor);
  empty_add_->setMinimumWidth(180);
  empty_title_->setAlignment(Qt::AlignCenter);
  empty_hint_->setAlignment(Qt::AlignCenter);
  empty_hint_->setWordWrap(true);
  empty_hint_->setFixedWidth(470);
  elay->addWidget(mark, 0, Qt::AlignHCenter);
  elay->addSpacing(6);
  elay->addWidget(empty_title_, 0, Qt::AlignHCenter);
  elay->addWidget(empty_hint_, 0, Qt::AlignHCenter);
  elay->addSpacing(10);
  elay->addWidget(empty_add_, 0, Qt::AlignHCenter);
  empty_state_->hide();

  auto* center = new QWidget(this);
  auto* clay = new QVBoxLayout(center);
  clay->setContentsMargins(0, 0, 0, 0);
  clay->setSpacing(1);
  albums_grid_ = new TileGrid(covers_, [this](int i) {
    const AlbumSummary& a = albums_[static_cast<std::size_t>(i)];
    const TileItem item = album_item(a);
    return detail_for(album_track_ids(a), item.title, item.subtitle);
  }, this);
  album_tracks_view_ = new AlbumTracksView(covers_, cache_, [this](int i) {
    return album_track_ids(albums_[static_cast<std::size_t>(i)]);
  }, this);
  genres_view_ = new GenresView(covers_, [this](int i) {
    const AlbumSummary& a = albums_[static_cast<std::size_t>(i)];
    const TileItem item = album_item(a);
    return detail_for(album_track_ids(a), item.title, item.subtitle);
  }, center);
  views_ = new QStackedWidget(this);
  views_->addWidget(table_);
  views_->addWidget(album_tracks_view_);
  views_->addWidget(albums_grid_);
  views_->addWidget(genres_view_);
  playlists_view_ = new PlaylistsView(covers_, center);
  views_->addWidget(playlists_view_);
  playlist_head_ = new PlaylistHead(center);
  playlist_head_->hide();
  clay->addWidget(playlist_head_);
  now_playing_stage_ = new NowPlayingStage(covers_, lyrics_, center);
  now_playing_stage_->set_audio_tap([this](std::span<float> out) { return app_.engine.recent_samples(out); });
  views_->addWidget(now_playing_stage_);
  clay->addWidget(views_, 1);
  empty_state_->setParent(center);
  center->installEventFilter(this);

  now_playing_ = new NowPlayingPanel(covers_, this);
  queue_view_ = new QTableView(this);
  queue_view_->setObjectName("queue_view");
  queue_view_->setModel(&queue_model_);
  queue_view_->setItemDelegate(new TrackDelegate(queue_view_));
  queue_view_->setMouseTracking(true);
  queue_view_->setSelectionBehavior(QAbstractItemView::SelectRows);
  queue_view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  queue_view_->setShowGrid(false);
  queue_view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  queue_view_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  queue_view_->verticalHeader()->hide();
  queue_view_->verticalHeader()->setDefaultSectionSize(kTwoLineRowHeight);
  queue_view_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  queue_view_->horizontalHeader()->hide();
  queue_view_->horizontalHeader()->setStretchLastSection(false);
  queue_view_->horizontalHeader()->setSectionResizeMode(QueueModel::Title, QHeaderView::Stretch);
  queue_view_->horizontalHeader()->setSectionResizeMode(QueueModel::Artist, QHeaderView::Interactive);
  queue_view_->setColumnWidth(QueueModel::Marker, 44);
  queue_view_->setColumnWidth(QueueModel::Time, 64);
  queue_view_->setColumnHidden(QueueModel::Artist, true);  // shown under the title instead
  queue_view_->setFrameShape(QFrame::NoFrame);
  queue_view_->setContextMenuPolicy(Qt::CustomContextMenu);
  queue_view_->setDragEnabled(true);
  queue_view_->setDragDropMode(QAbstractItemView::InternalMove);
  queue_view_->setDragDropOverwriteMode(false);
  queue_view_->setDropIndicatorShown(true);
  queue_view_->setDefaultDropAction(Qt::MoveAction);
  connect(&queue_model_, &QueueModel::move_requested, this, &MainWindow::move_queue_rows);

  auto* queue_head = new QWidget(this);
  queue_head->setObjectName("queue_head");
  queue_head->setAttribute(Qt::WA_StyledBackground);
  auto* qhl = new QHBoxLayout(queue_head);
  qhl->setContentsMargins(18, 8, 10, 8);
  auto* queue_label = new QLabel(tr("UP NEXT"), queue_head);
  queue_label->setObjectName("section_title");
  queue_count_ = new QLabel(queue_head);
  queue_count_->setObjectName("np_album");
  auto* clear_queue = new QPushButton(tr("Clear"), queue_head);
  clear_queue->setObjectName("flat");
  clear_queue->setCursor(Qt::PointingHandCursor);
  qhl->addWidget(queue_label);
  qhl->addWidget(queue_count_);
  qhl->addStretch();
  qhl->addWidget(clear_queue);
  connect(clear_queue, &QPushButton::clicked, this, [this] { app_.controller.clear(); });

  auto* side = new QSplitter(Qt::Vertical, this);
  side->setChildrenCollapsible(false);
  side->setHandleWidth(1);
  side->addWidget(now_playing_);
  auto* queue_box = new QWidget(this);
  queue_box->setObjectName("queue_box");
  auto* qlay = new QVBoxLayout(queue_box);
  qlay->setContentsMargins(0, 0, 0, 0);
  qlay->setSpacing(0);
  qlay->addWidget(queue_head);
  qlay->addWidget(queue_view_, 1);
  side->addWidget(queue_box);
  side->setStretchFactor(0, 3);
  side->setStretchFactor(1, 2);

  main_split_ = new QSplitter(Qt::Horizontal, this);
  main_split_->setChildrenCollapsible(false);
  main_split_->setHandleWidth(9);
  main_split_->addWidget(nav_);
  main_split_->addWidget(center);
  main_split_->addWidget(side);
  main_split_->setStretchFactor(0, 0);
  main_split_->setStretchFactor(1, 1);
  main_split_->setStretchFactor(2, 0);
  main_split_->setSizes({200, 760, 340});
  side->setObjectName("side_split");

  transport_ = new TransportBar(this);

  // Top bar: brand, search, view toggle.
  auto* top = new QWidget(this);
  top->setObjectName("topbar");
  top->setAttribute(Qt::WA_StyledBackground);
  auto* tlay = new QHBoxLayout(top);
  tlay->setContentsMargins(16, 6, 16, 10);
  tlay->setSpacing(10);
  auto* brand = new QLabel("BeatHive", top);
  brand->setObjectName("brand");
  tlay->addWidget(new BrandMark(28, top));
  tlay->addWidget(brand);
  tlay->addSpacing(28);
  search_->setMinimumWidth(240);
  search_->setMaximumWidth(480);
  search_->setFixedHeight(34);
  tlay->addWidget(search_, 3);
  tlay->addStretch(2);
  filter_button_ = new IconButton(Glyph::Columns, 34, 20, top);
  filter_button_->setCheckable(true);
  filter_button_->setChecked(true);
  filter_button_->setToolTip(tr("Show or hide the filter browser (F7)"));
  filter_button_->hide();

  auto refresh_search_icons = [this] {
    search_action_->setIcon(glyph_icon(Glyph::Search, theme().faint));
    clear_action_->setIcon(glyph_icon(Glyph::Close, theme().dim));
  };
  search_action_ = search_->addAction(QIcon(), QLineEdit::LeadingPosition);
  clear_action_ = search_->addAction(QIcon(), QLineEdit::TrailingPosition);
  clear_action_->setVisible(false);
  refresh_search_icons();
  connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, refresh_search_icons);
  connect(search_, &QLineEdit::textChanged, this, [this](const QString& t) { clear_action_->setVisible(!t.isEmpty()); });
  connect(clear_action_, &QAction::triggered, search_, &QLineEdit::clear);

  // The view selector gets a strip of its own under the top bar, centred.
  auto* viewbar = new QWidget(this);
  viewbar->setObjectName("viewbar");
  viewbar->setAttribute(Qt::WA_StyledBackground);
  view_selector_ = new ViewSelector(viewbar);
  auto* vlay = new QHBoxLayout(viewbar);
  vlay->setContentsMargins(16, 0, 16, 10);
  vlay->addStretch();
  vlay->addWidget(view_selector_);
  vlay->addStretch();

  auto* root = new QWidget(this);
  auto* rlay = new QVBoxLayout(root);
  rlay->setContentsMargins(0, 0, 0, 0);
  rlay->setSpacing(0);
  rlay->addWidget(top);
  rlay->addWidget(viewbar);
  rlay->addWidget(main_split_, 1);
  rlay->addWidget(transport_);
  setCentralWidget(root);
  setMinimumSize(1100, 620);

  status_label_ = new QLabel(this);
  progress_ = new QProgressBar(this);
  progress_->setMaximumWidth(180);
  statusBar()->setSizeGripEnabled(false);
  statusBar()->setContentsMargins(14, 0, 14, 0);
  progress_->setTextVisible(false);
  progress_->hide();
  statusBar()->addWidget(status_label_, 1);
  statusBar()->addPermanentWidget(progress_);
  update_button_ = new QPushButton(this);
  update_button_->setObjectName("update_button");
  update_button_->setCursor(Qt::PointingHandCursor);
  update_button_->hide();
  statusBar()->addPermanentWidget(update_button_);
  connect(update_button_, &QPushButton::clicked, this, [this] { install_update(); });
  connect(&updater_, &Updater::downloading, this, [this](const QString& v) {
    statusBar()->showMessage(tr("Downloading BeatHive %1…").arg(v), 8000);
  });
  connect(&updater_, &Updater::updateReady, this, [this](const QString& v) {
    update_button_->setText(tr("Restart to update to %1").arg(v));
    update_button_->show();
  });
  connect(&updater_, &Updater::installFinished, this, [this](bool ok, const QString& error, bool wrong_password) {
    if (ok) {
      close();  // saves settings; the new version starts once this one is gone
      qApp->quit();
      return;
    }
    update_button_->setEnabled(true);
    update_button_->setText(tr("Restart to update to %1").arg(updater_.ready_version()));
    if (wrong_password) install_update(error);
    else if (!error.isEmpty()) QMessageBox::warning(this, tr("Update"), error);
  });
  connect(&updater_, &Updater::upToDate, this, [this] {
    QMessageBox::information(this, tr("Check for Updates"), tr("You have the latest BeatHive (%1).").arg(Updater::current_version()));
  });
  connect(&updater_, &Updater::failed, this, [this](const QString& msg, bool user_asked) {
    if (user_asked) QMessageBox::information(this, tr("Check for Updates"), msg);
  });

  // --- wiring ---
  connect(nav_, &NavTree::selectionChanged, this, [this] {
    if (const auto pid = nav_->current_playlist()) return open_playlist(*pid);
    user_sorted_ = false;
    // Picking an artist or a library source from Now Playing or Playlists means "show me that": go
    // back to the library view used last.
    const auto mode = view_selector_->mode();
    if (mode == ViewMode::NowPlaying || mode == ViewMode::Playlists) view_selector_->set_mode(last_library_mode_);
    reload_timer_.start();
  });
  connect(nav_, &NavTree::newPlaylistRequested, this, [this] { new_playlist_dialog(); });
  connect(playlists_view_, &PlaylistsView::newRequested, this, [this] { new_playlist_dialog(); });
  connect(playlists_view_, &PlaylistsView::importRequested, this, &MainWindow::import_m3u);
  connect(playlists_view_->grid(), &TileGrid::activated, this, [this](int i) {
    if (i >= 0 && static_cast<std::size_t>(i) < playlists_.size()) open_playlist(playlists_[static_cast<std::size_t>(i)].id);
  });
  connect(playlists_view_->grid(), &TileGrid::play_requested, this, [this](int i, int, bool) {
    if (i >= 0 && static_cast<std::size_t>(i) < playlists_.size()) play_playlist(playlists_[static_cast<std::size_t>(i)].id, false);
  });
  connect(playlists_view_->grid(), &TileGrid::context_requested, this, [this](int i, const QPoint& global) {
    if (i >= 0 && static_cast<std::size_t>(i) < playlists_.size()) show_playlist_menu(playlists_[static_cast<std::size_t>(i)].id, global);
  });
  connect(playlist_head_, &PlaylistHead::backRequested, this, &MainWindow::close_playlist);
  connect(playlist_head_, &PlaylistHead::playRequested, this, [this](bool shuffle) {
    if (open_playlist_) play_playlist(*open_playlist_, shuffle);
  });
  connect(playlist_head_, &PlaylistHead::menuRequested, this, [this](const QPoint& global) {
    if (open_playlist_) show_playlist_menu(open_playlist_, global);
  });
  connect(nav_, &NavTree::playlistMenuRequested, this, &MainWindow::show_playlist_menu);
  connect(nav_, &NavTree::tracksDropped, this, &MainWindow::add_to_playlist);
  connect(&model_, &TrackTableModel::move_requested, this, &MainWindow::move_playlist_rows);
  auto* remove_rows = new QShortcut(QKeySequence::Delete, table_, nullptr, nullptr, Qt::WidgetShortcut);
  connect(remove_rows, &QShortcut::activated, this, [this] {
    if (current_playlist() && playlist_manual_) remove_playlist_rows(selected_rows());
  });
  connect(search_, &QLineEdit::textChanged, this, [this] {
    artists_stale_ = true;
    search_timer_.start();
  });
  connect(empty_add_, &QPushButton::clicked, this, &MainWindow::add_folder_dialog);
  connect(filter_, &FilterBrowser::filterChanged, this, &MainWindow::reload_tracks);
  connect(genres_view_->genres_grid(), &TileGrid::activated, this, [this](int i) {
    selected_genre_ = genres_[static_cast<std::size_t>(i)].name;
    genres_view_->albums_grid()->set_expanded(-1);
    reload_tracks();
    genres_view_->albums_grid()->verticalScrollBar()->setValue(0);
  });
  connect(genres_view_->genres_grid(), &TileGrid::play_requested, this, [this](int i, int, bool) {
    play_genre(genres_[static_cast<std::size_t>(i)].name, false);
  });
  connect(genres_view_->genres_grid(), &TileGrid::context_requested, this, [this](int i, const QPoint& global) {
    show_genre_menu(genres_[static_cast<std::size_t>(i)].name, global);
  });
  connect(genres_view_, &GenresView::backRequested, this, [this] {
    selected_genre_.reset();
    reload_tracks();
    genres_view_->genres_grid()->setFocus();
  });
  connect(genres_view_, &GenresView::playRequested, this, [this](bool shuffle) {
    if (selected_genre_) play_genre(*selected_genre_, shuffle);
  });
  connect(genres_view_->albums_grid(), &TileGrid::play_requested, this, [this](int i, int row, bool album_current) {
    if (album_current) app_.controller.toggle_pause();
    else play_ids(album_track_ids(albums_[static_cast<std::size_t>(i)]), row);
  });
  connect(genres_view_->albums_grid(), &TileGrid::context_requested, this, [this](int i, const QPoint& global) {
    show_tile_menu(album_track_ids(albums_[static_cast<std::size_t>(i)]), -1, global, tr("Play Album"));
  });
  connect(view_selector_, &ViewSelector::modeChanged, this, &MainWindow::set_view_mode);
  connect(now_playing_stage_, &NowPlayingStage::fullscreenRequested, this, &MainWindow::set_stage_fullscreen);
  connect(now_playing_stage_, &NowPlayingStage::previousRequested, this, [this] { app_.controller.previous(); });
  connect(now_playing_stage_, &NowPlayingStage::nextRequested, this, [this] { app_.controller.next(); });
  connect(now_playing_stage_, &NowPlayingStage::playPauseRequested, this, [this] { app_.controller.toggle_pause(); });
  connect(&lyrics_, &LyricsService::progress, this, [this](int done, int total, int found) {
    if (total <= 0) return;
    if (done < total) statusBar()->showMessage(tr("Finding lyrics… %1 of %2").arg(done + 1).arg(total));
    else if (total == 1) statusBar()->showMessage(found ? tr("Lyrics saved.") : tr("No timed lyrics found on LRCLIB."), 5000);
    else statusBar()->showMessage(tr("Lyrics found for %1 of %2 songs.").arg(found).arg(total), 8000);
  });
  connect(now_playing_stage_, &NowPlayingStage::seekRequested, this, [this](std::chrono::milliseconds at) {
    app_.engine.seek(at);
#ifdef BH_HAS_MPRIS
    if (mpris_) mpris_->notify_seeked(at);
#endif
  });
  connect(albums_grid_, &TileGrid::play_requested, this, [this](int i, int row, bool album_current) {
    if (album_current) app_.controller.toggle_pause();
    else play_ids(album_track_ids(albums_[static_cast<std::size_t>(i)]), row);
  });
  connect(albums_grid_, &TileGrid::context_requested, this, [this](int i, const QPoint& global) {
    show_tile_menu(album_track_ids(albums_[static_cast<std::size_t>(i)]), -1, global, tr("Play Album"));
  });
  connect(album_tracks_view_, &AlbumTracksView::play_requested, this, [this](int i, int row, bool album_current) {
    if (album_current) app_.controller.toggle_pause();
    else play_ids(album_track_ids(albums_[static_cast<std::size_t>(i)]), row);
  });
  connect(album_tracks_view_, &AlbumTracksView::context_requested, this, [this](int i, int row, const QPoint& global) {
    show_tile_menu(album_track_ids(albums_[static_cast<std::size_t>(i)]), row, global, row < 0 ? tr("Play Album") : tr("Play"));
  });
  connect(header, &QHeaderView::sortIndicatorChanged, this, [this](int col, Qt::SortOrder order) {
    auto f = TrackTableModel::sort_field(col);
    if (!f) return;  // not sortable; leave the previous sort in place
    sort_field_ = *f;
    sort_desc_ = order == Qt::DescendingOrder;
    user_sorted_ = true;
    reload_tracks();
  });
  connect(header, &QHeaderView::customContextMenuRequested, this, &MainWindow::show_header_menu);
  connect(delegate, &TrackDelegate::rating_clicked, this, [this](const QModelIndex& i, int stars) {
    if (const TrackId id = model_.id_at(i.row())) set_rating(id, stars);
  });
  for (TileGrid* grid : {albums_grid_, genres_view_->albums_grid()}) {
    connect(grid, &TileGrid::track_context_requested, this, [this](int i, int row, const QPoint& global) {
      if (i >= 0 && static_cast<std::size_t>(i) < albums_.size())
        show_tile_menu(album_track_ids(albums_[static_cast<std::size_t>(i)]), row, global, tr("Play"));
    });
    connect(grid, &TileGrid::rating_requested, this, &MainWindow::set_rating);
    connect(grid, &TileGrid::loved_requested, this, [this](TrackId id, bool loved) { set_loved({id}, loved); });
  }
  connect(album_tracks_view_, &AlbumTracksView::rating_requested, this, &MainWindow::set_rating);
  connect(album_tracks_view_, &AlbumTracksView::loved_requested, this, [this](TrackId id, bool loved) { set_loved({id}, loved); });
  connect(delegate, &TrackDelegate::loved_clicked, this, [this](const QModelIndex& i, bool loved) {
    if (const TrackId id = model_.id_at(i.row())) set_loved({id}, loved);
  });
  connect(table_, &QTableView::doubleClicked, this, [this](const QModelIndex& i) { play_row(i.row()); });
  connect(table_, &QTableView::customContextMenuRequested, this, &MainWindow::show_track_menu);
  for (auto key : {Qt::Key_Return, Qt::Key_Enter})
    connect(new QShortcut(QKeySequence(key), table_, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, this,
            [this] {
              if (auto i = table_->currentIndex(); i.isValid()) play_row(i.row());
            });
  connect(new QShortcut(QKeySequence(Qt::Key_Space), table_, nullptr, nullptr, Qt::WidgetShortcut),
          &QShortcut::activated, this, [this] { app_.controller.toggle_pause(); });
  connect(queue_view_, &QTableView::doubleClicked, this, [this](const QModelIndex& i) {
    app_.controller.play_entry(queue_model_.entry_id_at(i.row()));
  });
  connect(new QShortcut(QKeySequence(Qt::Key_Delete), queue_view_, nullptr, nullptr, Qt::WidgetShortcut),
          &QShortcut::activated, this, [this] {
            std::vector<std::uint64_t> ids;
            for (auto& i : queue_view_->selectionModel()->selectedRows()) ids.push_back(queue_model_.entry_id_at(i.row()));
            for (auto id : ids) app_.controller.remove(id);
          });
  connect(queue_view_, &QTableView::customContextMenuRequested, this, [this](const QPoint& pos) {
    const auto clicked = queue_view_->indexAt(pos);
    if (clicked.isValid() && !queue_view_->selectionModel()->isRowSelected(clicked.row())) queue_view_->selectRow(clicked.row());
    QMenu menu(this);
    auto* play_now = menu.addAction(tr("Play"));
    auto* next = menu.addAction(tr("Queue Next"));
    menu.addSeparator();
    auto* remove = menu.addAction(tr("Remove from Queue"));
    auto* clear = menu.addAction(tr("Clear Queue"));
    const bool any = clicked.isValid();
    play_now->setEnabled(any);
    next->setEnabled(any);
    remove->setEnabled(any);
    auto* picked = menu.exec(queue_view_->viewport()->mapToGlobal(pos));
    if (picked == play_now) {
      app_.controller.play_entry(queue_model_.entry_id_at(clicked.row()));
    } else if (picked == next) {
      // Move the picked songs to right after the one playing, keeping their order.
      std::vector<int> rows;
      for (auto& i : queue_view_->selectionModel()->selectedRows()) rows.push_back(i.row());
      std::sort(rows.begin(), rows.end());
      move_queue_rows(rows, -1);
    } else if (picked == remove) {
      std::vector<std::uint64_t> ids;
      for (auto& i : queue_view_->selectionModel()->selectedRows()) ids.push_back(queue_model_.entry_id_at(i.row()));
      for (auto id : ids) app_.controller.remove(id);
    } else if (picked == clear) {
      app_.controller.clear();
    }
  });

  auto& ctl = app_.controller;
  connect(transport_, &TransportBar::previousClicked, this, [&ctl] { ctl.previous(); });
  connect(transport_, &TransportBar::nextClicked, this, [&ctl] { ctl.next(); });
  connect(transport_, &TransportBar::playPauseClicked, this, [&ctl] { ctl.toggle_pause(); });
  connect(transport_, &TransportBar::stopClicked, this, [&ctl] { ctl.stop(); });
  connect(transport_, &TransportBar::seekRequested, this,
          [this](qint64 ms) {
            const auto pos = std::chrono::milliseconds(ms);
            app_.engine.seek(pos);
#ifdef BH_HAS_MPRIS
            if (mpris_) mpris_->notify_seeked(pos);
#endif
          });
  connect(transport_, &TransportBar::volumeChanged, this,
          [this](int pct) { app_.engine.set_volume(slider_to_gain(pct)); });
  connect(transport_, &TransportBar::shuffleToggled, this, [&ctl](bool on) { ctl.set_shuffle(on); });
  connect(transport_, &TransportBar::repeatChanged, this, [&ctl](RepeatMode m) { ctl.set_repeat(m); });
}

void MainWindow::build_menus() {
  auto& ctl = app_.controller;

  auto* file = menuBar()->addMenu(tr("&File"));
  file->addAction(tr("Library &Folders…"), QKeySequence(Qt::CTRL | Qt::Key_O), this, &MainWindow::add_folder_dialog);
  file->addAction(tr("&Rescan Library"), QKeySequence(Qt::Key_F5), this, [this] { library_.scan_all(); });
  file->addSeparator();
  file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

  auto* tools = menuBar()->addMenu(tr("&Tools"));
  tools->addAction(tr("Last.fm…"), this, &MainWindow::lastfm_settings_dialog);
  tools->addAction(tr("Fix Featured Artists…"), this, [this] { fix_featured_artists_dialog({}); });

  auto* view = menuBar()->addMenu(tr("&View"));
  filter_action_ = view->addAction(tr("&Filter Browser"));
  filter_action_->setCheckable(true);
  filter_action_->setChecked(true);
  filter_action_->setShortcut(QKeySequence(Qt::Key_F7));
  connect(filter_action_, &QAction::toggled, this, [this](bool on) {
  filter_->setVisible(false);
    reload_tracks();
  });
  side_action_ = view->addAction(tr("&Now Playing Panel"));
  side_action_->setCheckable(true);
  side_action_->setChecked(true);
  side_action_->setShortcut(QKeySequence(Qt::Key_F8));
  connect(side_action_, &QAction::toggled, this, [this](bool on) {
    main_split_->widget(2)->setVisible(on);
    transport_->set_queue_checked(on);
  });
  connect(transport_, &TransportBar::queueToggled, side_action_, &QAction::setChecked);
  connect(transport_, &TransportBar::lovedToggled, this, [this](bool loved) {
    if (shown_track_) set_loved({shown_track_}, loved);
  });
  connect(filter_button_, &QAbstractButton::toggled, filter_action_, &QAction::setChecked);
  connect(filter_action_, &QAction::toggled, filter_button_, [this](bool on) {
    QSignalBlocker b(filter_button_);
    filter_button_->setChecked(on);
  });
  auto* modes = new QActionGroup(this);
  tracks_view_action_ = view->addAction(tr("&Tracks"));
  album_tracks_view_action_ = view->addAction(tr("&Album && Tracks"));
  covers_view_action_ = view->addAction(tr("Album &Covers"));
  genres_view_action_ = view->addAction(tr("&Genres"));
  playlists_view_action_ = view->addAction(tr("&Playlists"));
  now_playing_view_action_ = view->addAction(tr("&Now Playing"));
  tracks_view_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
  album_tracks_view_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_2));
  covers_view_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_3));
  genres_view_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_4));
  playlists_view_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_5));
  now_playing_view_action_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_6));
  for (auto* a : {tracks_view_action_, album_tracks_view_action_, covers_view_action_, genres_view_action_, playlists_view_action_, now_playing_view_action_}) {
    a->setCheckable(true);
    modes->addAction(a);
  }
  tracks_view_action_->setChecked(true);
  connect(tracks_view_action_, &QAction::triggered, this, [this] { view_selector_->set_mode(ViewMode::Tracks); });
  connect(album_tracks_view_action_, &QAction::triggered, this, [this] { view_selector_->set_mode(ViewMode::AlbumTracks); });
  connect(covers_view_action_, &QAction::triggered, this, [this] { view_selector_->set_mode(ViewMode::Covers); });
  connect(genres_view_action_, &QAction::triggered, this, [this] { view_selector_->set_mode(ViewMode::Genres); });
  connect(playlists_view_action_, &QAction::triggered, this, [this] { view_selector_->set_mode(ViewMode::Playlists); });
  connect(now_playing_view_action_, &QAction::triggered, this, [this] { view_selector_->set_mode(ViewMode::NowPlaying); });
  view->addSeparator();
  build_sort_menu(view->addMenu(tr("S&ort")));
  view->addSeparator();
  auto* personalize = view->addAction(tr("&Personalize…"), QKeySequence(Qt::CTRL | Qt::Key_Comma), this, &MainWindow::personalize_dialog);
  personalize->setMenuRole(QAction::PreferencesRole);
  view->addSeparator();
  view->addAction(tr("&Search"), QKeySequence::Find, this, [this] {
    search_->setFocus();
    search_->selectAll();
  });

  auto* play = menuBar()->addMenu(tr("&Playback"));
  play->addAction(tr("&Play / Pause"), QKeySequence(Qt::CTRL | Qt::Key_Space), this, [&ctl] { ctl.toggle_pause(); });
  play->addAction(tr("&Stop"), QKeySequence(Qt::CTRL | Qt::Key_Period), this, [&ctl] { ctl.stop(); });
  play->addAction(tr("&Next"), QKeySequence(Qt::CTRL | Qt::Key_Right), this, [&ctl] { ctl.next(); });
  play->addAction(tr("Pre&vious"), QKeySequence(Qt::CTRL | Qt::Key_Left), this, [&ctl] { ctl.previous(); });
  play->addSeparator();
  play->addAction(tr("Volume &Up"), QKeySequence(Qt::CTRL | Qt::Key_Up), this,
                  [this] { transport_->set_volume_percent(std::min(100, transport_->volume_percent() + 5)); app_.engine.set_volume(slider_to_gain(transport_->volume_percent())); });
  play->addAction(tr("Volume &Down"), QKeySequence(Qt::CTRL | Qt::Key_Down), this,
                  [this] { transport_->set_volume_percent(std::max(0, transport_->volume_percent() - 5)); app_.engine.set_volume(slider_to_gain(transport_->volume_percent())); });
  play->addSeparator();
  play->addAction(tr("&Equalizer…"), QKeySequence(Qt::CTRL | Qt::Key_E), this, &MainWindow::equalizer_dialog);
  auto* rg = play->addMenu(tr("&ReplayGain"));
  auto* rg_modes = new QActionGroup(this);
  const std::pair<ReplayGainMode, QString> rg_choices[] = {
      {ReplayGainMode::Off, tr("&Off")}, {ReplayGainMode::Track, tr("&Track")}, {ReplayGainMode::Album, tr("&Album")}};
  for (const auto& [mode, label] : rg_choices) {
    auto* a = rg->addAction(label);
    a->setCheckable(true);
    rg_modes->addAction(a);
    rg_mode_actions_.push_back({mode, a});
    connect(a, &QAction::triggered, this, [this, mode] {
      settings_.setValue("playback/replay_gain", static_cast<int>(mode));
      apply_audio_settings();
    });
  }
  rg->addSeparator();
  prevent_clipping_action_ = rg->addAction(tr("&Prevent Clipping"));
  prevent_clipping_action_->setCheckable(true);
  connect(prevent_clipping_action_, &QAction::toggled, this, [this](bool on) {
    settings_.setValue("playback/prevent_clipping", on);
    apply_audio_settings();
  });
  auto* rg_hint = rg->addAction(tr("Uses ReplayGain tags; takes effect from the next track"));
  rg_hint->setEnabled(false);

  auto* help = menuBar()->addMenu(tr("&Help"));
  help->addAction(tr("Check for &Updates…"), this, [this] { updater_.check(true); });
  auto* auto_update = help->addAction(tr("Update &Automatically"));
  auto_update->setCheckable(true);
  auto_update->setChecked(updater_.automatic());
  auto_update->setEnabled(updater_.supported());
  connect(auto_update, &QAction::toggled, this, [this](bool on) { updater_.set_automatic(on); });
  help->addSeparator();
  help->addAction(tr("&About BeatHive"), this, [this] {
    const QString version = Updater::current_version();
    QMessageBox::about(this, tr("About BeatHive"),
                       tr("<b>BeatHive</b> %1<br>A music library manager and player.")
                           .arg(version.isEmpty() ? tr("(development build)") : version));
  });
}

Personalization MainWindow::personalization() const {
  Personalization p = prefs_;
  // The stage has its own buttons for these, so it is the source of truth.
  switch (now_playing_stage_->layout()) {
    case NowPlayingStage::Layout::Lyrics: p.stage_layout = Personalization::StageLayout::Lyrics; break;
    case NowPlayingStage::Layout::Album: p.stage_layout = Personalization::StageLayout::CoverAndLyrics; break;
    case NowPlayingStage::Layout::Cover: p.stage_layout = Personalization::StageLayout::CoverOnly; break;
  }
  p.stage_controls = now_playing_stage_->controls_enabled();
  return p;
}

void MainWindow::apply_personalization(const Personalization& p, bool theme_too) {
  const bool theme_changed = p.theme != prefs_.theme || p.accent != prefs_.accent;
  prefs_ = p;
  if (theme_too && theme_changed) {
    apply_theme(*qApp, p.theme, p.accent);
    sync_playback();  // cover placeholders and icons pick up the new colours
  }
  for (TileGrid* grid : {albums_grid_, genres_view_->albums_grid(), genres_view_->genres_grid(), playlists_view_->grid()}) grid->set_cover_size(p.cover_size);
  for (TileGrid* grid : {albums_grid_, genres_view_->albums_grid()}) {
    grid->set_compact(p.compact_covers);
    grid->set_titles_visible(p.cover_titles);
  }
  nav_->set_library_shortcuts_visible(p.library_shortcuts);
  nav_->set_playlists_visible(p.sidebar_playlists);
  if (p.hide_featured_artists != hide_featured_) {
    hide_featured_ = p.hide_featured_artists;
    artists_stale_ = true;
    reload_timer_.start();
  }
  now_playing_stage_->set_layout(p.stage_layout == Personalization::StageLayout::CoverAndLyrics ? NowPlayingStage::Layout::Album
                                 : p.stage_layout == Personalization::StageLayout::CoverOnly    ? NowPlayingStage::Layout::Cover
                                                                                                : NowPlayingStage::Layout::Lyrics);
  now_playing_stage_->set_controls_enabled(p.stage_controls);
}

void MainWindow::personalize_dialog() {
  if (personalize_) {
    personalize_->raise();
    personalize_->activateWindow();
    return;
  }
  personalize_ = new PersonalizeDialog(personalization(), this);
  personalize_->setAttribute(Qt::WA_DeleteOnClose);
  connect(personalize_, &PersonalizeDialog::changed, this, [this](const Personalization& p) {
    apply_personalization(p, true);
    save_settings();
  });
  personalize_->show();
}

void MainWindow::lastfm_settings_dialog() {
  LastFmDialog dialog(lastfm_, this);
  connect(&dialog, &LastFmDialog::scrobblingToggled, this, [this](bool on) {
    if (on && shown_track_)
      if (const Track* track = cache_.get(shown_track_)) lastfm_.send_now_playing(*track);
  });
  dialog.exec();
  // Closing the dialog mid-approval is fine: polling continues and the status bar reports the result.
}

// Moves queue rows (ascending) to just before row `before`; -1 = right after the song playing.
void MainWindow::move_queue_rows(const std::vector<int>& rows, int before) {
  if (rows.empty()) return;
  auto snap = app_.controller.snapshot();
  std::vector<std::uint64_t> ids;
  for (int r : rows)
    if (r >= 0 && static_cast<std::size_t>(r) < snap.entries.size()) ids.push_back(snap.entries[static_cast<std::size_t>(r)].entry_id);
  for (std::size_t k = 0; k < ids.size(); ++k) {
    snap = app_.controller.snapshot();
    auto index_of = [&](std::uint64_t id) {
      for (std::size_t i = 0; i < snap.entries.size(); ++i)
        if (snap.entries[i].entry_id == id) return static_cast<int>(i);
      return -1;
    };
    const int from = index_of(ids[k]);
    int to;
    if (before < 0) {
      const int cur = snap.now_playing ? index_of(*snap.now_playing) : -1;
      to = (k == 0 ? cur : index_of(ids[k - 1])) + 1;
    } else {
      to = k == 0 ? before : index_of(ids[k - 1]) + 1;
    }
    if (from < 0) continue;
    if (from < to) --to;  // removing `from` shifts everything after it up
    to = std::clamp(to, 0, static_cast<int>(snap.entries.size()) - 1);
    if (from != to) app_.controller.move(static_cast<std::size_t>(from), static_cast<std::size_t>(to));
  }
}

std::unordered_set<std::int64_t> MainWindow::tracks_in_playback() const {
  std::unordered_set<std::int64_t> busy;
  const auto snap = app_.controller.snapshot();
  if (!snap.now_playing) return busy;
  for (std::size_t i = 0; i < snap.entries.size(); ++i)
    if (snap.entries[i].entry_id == *snap.now_playing) {
      busy.insert(snap.entries[i].track.value);
      busy.insert(snap.entries[(i + 1) % snap.entries.size()].track.value);  // decoded ahead (gapless)
    }
  return busy;
}

void MainWindow::install_update(const QString& retry_note) {
  if (updater_.installing()) return;
  QString password;
  if (updater_.needs_password()) {
    bool ok = false;
    const QString prompt = (retry_note.isEmpty() ? QString() : retry_note + "\n\n") +
                           tr("Installing BeatHive %1 needs your system password (for sudo).").arg(updater_.ready_version());
    password = QInputDialog::getText(this, tr("Install Update"), prompt, QLineEdit::Password, {}, &ok);
    if (!ok) return;
  }
  update_button_->setEnabled(false);
  update_button_->setText(tr("Installing…"));
  updater_.install(password);
  password.fill(QChar(0));
}

void MainWindow::set_rating(TrackId id, int stars) {
  if (auto r = db::TrackRepo(app_.db).set_rating(id, Rating::clamped(stars)); !r) {
    statusBar()->showMessage(tr("Couldn't save the rating: %1").arg(qs(r.error().message)), 6000);
    return;
  }
  model_.refresh_track(id);
  album_tracks_view_->viewport()->update();
}

void MainWindow::set_loved(const std::vector<TrackId>& ids, bool loved) {
  db::TrackRepo repo(app_.db);
  for (TrackId id : ids) {
    if (auto r = repo.set_loved(id, loved); !r) {
      statusBar()->showMessage(tr("Couldn't save the heart: %1").arg(qs(r.error().message)), 6000);
      return;
    }
    model_.refresh_track(id);
    if (const Track* t = cache_.get(id)) lastfm_.love(*t, loved);
    if (id == shown_track_) transport_->set_loved(true, loved);
  }
  album_tracks_view_->viewport()->update();
}

// ------------------------------------------------------------ playlists

void MainWindow::reload_playlists() {
  auto list = db::PlaylistRepo(app_.db).list();
  playlists_ = list ? std::move(*list) : std::vector<Playlist>{};
  sort_playlists(playlists_, playlist_sort_);
  nav_->set_playlists(playlists_);
  if (open_playlist_ && std::none_of(playlists_.begin(), playlists_.end(), [this](const Playlist& p) { return p.id == *open_playlist_; }))
    open_playlist_.reset();
  if (view_selector_->mode() == ViewMode::Playlists && !open_playlist_) {
    views_->setCurrentWidget(playlists_view_);
    playlist_head_->hide();
    reload_playlist_tiles();
  }
}

void MainWindow::reload_playlist_tiles() {
  std::vector<TileItem> items;
  items.reserve(playlists_.size());
  for (const auto& p : playlists_) {
    const auto ids = playlist_track_ids(p.id);
    TileItem item;
    item.title = qs(p.name);
    item.key = QString::number(p.id.value);
    item.subtitle = count_text(ids.size());
    for (std::size_t i = 0; i < ids.size() && i < 60 && item.mosaic.size() < 4; ++i) {
      const Track* t = cache_.get(ids[i]);
      if (!t || !t->art) continue;
      if (!item.art) item.art = t->art;
      if (std::find(item.mosaic.begin(), item.mosaic.end(), t->art) == item.mosaic.end()) item.mosaic.push_back(t->art);
    }
    items.push_back(std::move(item));
  }
  playlists_view_->grid()->set_items(std::move(items));
  playlists_view_->set_meta(playlists_.empty() ? tr("No playlists yet. Make one with New Playlist, or right-click songs ▸ Add to Playlist.")
                                               : playlists_.size() == 1 ? tr("1 playlist") : tr("%1 playlists").arg(playlists_.size()));
}

std::optional<PlaylistId> MainWindow::current_playlist() const {
  return view_selector_->mode() == ViewMode::Playlists ? open_playlist_ : std::nullopt;
}

std::vector<TrackId> MainWindow::playlist_track_ids(PlaylistId id) {
  auto pl = db::PlaylistRepo(app_.db).get(id);
  if (!pl || !*pl) return {};
  if ((*pl)->kind == PlaylistKind::Manual) return (*pl)->items;
  auto r = db::Query(app_.db).resolve(*(*pl)->rules, std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
  return r ? std::move(*r) : std::vector<TrackId>{};
}

void MainWindow::open_playlist(PlaylistId id) {
  open_playlist_ = id;
  user_sorted_ = false;
  table_->clearSelection();
  if (view_selector_->mode() != ViewMode::Playlists) view_selector_->set_mode(ViewMode::Playlists);  // reloads
  else set_view_mode(ViewMode::Playlists);
  table_->scrollToTop();
}

void MainWindow::close_playlist() {
  open_playlist_.reset();
  user_sorted_ = false;
  if (nav_->current_playlist()) nav_->select(NavSource::AllMusic);
  if (view_selector_->mode() == ViewMode::Playlists) set_view_mode(ViewMode::Playlists);
}

void MainWindow::play_playlist(PlaylistId id, bool shuffle) {
  const auto ids = playlist_track_ids(id);
  if (ids.empty()) return;
  app_.controller.set_shuffle(shuffle);
  play_ids(ids, shuffle ? static_cast<int>(QRandomGenerator::global()->bounded(static_cast<quint32>(ids.size()))) : 0);
}

std::optional<PlaylistId> MainWindow::new_playlist_dialog(const std::vector<TrackId>& tracks) {
  bool ok = false;
  const QString name = QInputDialog::getText(this, tr("New Playlist"), tr("Name:"), QLineEdit::Normal,
                                             tr("New Playlist"), &ok).trimmed();
  if (!ok || name.isEmpty()) return std::nullopt;
  db::PlaylistRepo repo(app_.db);
  auto id = repo.create_manual(stdstr(name));
  if (!id) {
    QMessageBox::warning(this, tr("New Playlist"), qs(id.error().message));
    return std::nullopt;
  }
  if (!tracks.empty()) (void)repo.append_items(*id, tracks);
  reload_playlists();
  open_playlist(*id);
  return *id;
}

void MainWindow::add_to_playlist(PlaylistId id, const std::vector<TrackId>& tracks) {
  if (tracks.empty()) return;
  db::PlaylistRepo repo(app_.db);
  if (auto r = repo.append_items(id, tracks); !r) {
    statusBar()->showMessage(qs(r.error().message), 6000);
    return;
  }
  QString name;
  if (auto pl = repo.get(id); pl && *pl) name = qs((*pl)->name);
  statusBar()->showMessage(tracks.size() == 1 ? tr("Added 1 song to %1").arg(name)
                                              : tr("Added %1 songs to %2").arg(tracks.size()).arg(name), 4000);
  if (current_playlist() == id) reload_tracks();
}

void MainWindow::add_playlist_menu(QMenu& menu, const std::vector<TrackId>& tracks) {
  auto* sub = menu.addMenu(tr("Add to Playlist"));
  if (auto list = db::PlaylistRepo(app_.db).list())
    for (const auto& p : *list) {
      if (p.kind != PlaylistKind::Manual) continue;
      connect(sub->addAction(qs(p.name)), &QAction::triggered, this,
              [this, id = p.id, tracks] { add_to_playlist(id, tracks); });
    }
  if (!sub->isEmpty()) sub->addSeparator();
  connect(sub->addAction(tr("New Playlist…")), &QAction::triggered, this,
          [this, tracks] { new_playlist_dialog(tracks); });
}

void MainWindow::show_playlist_menu(std::optional<PlaylistId> id, const QPoint& global) {
  QMenu menu(this);
  if (id) {
    auto pl = db::PlaylistRepo(app_.db).get(*id);
    if (!pl || !*pl) return;
    const QString name = qs((*pl)->name);
    auto tracks = [this, id] { return playlist_track_ids(*id); };
    connect(menu.addAction(tr("Play")), &QAction::triggered, this, [this, id] { play_playlist(*id, false); });
    connect(menu.addAction(tr("Shuffle")), &QAction::triggered, this, [this, id] { play_playlist(*id, true); });
    connect(menu.addAction(tr("Queue Next")), &QAction::triggered, this, [this, tracks] {
      app_.controller.play_next(tracks());
    });
    connect(menu.addAction(tr("Add to Queue")), &QAction::triggered, this, [this, tracks] {
      app_.controller.enqueue(tracks());
    });
    menu.addSeparator();
    connect(menu.addAction(tr("Rename…")), &QAction::triggered, this, [this, id, name] {
      bool ok = false;
      const QString to = QInputDialog::getText(this, tr("Rename Playlist"), tr("Name:"), QLineEdit::Normal, name, &ok).trimmed();
      if (!ok || to.isEmpty() || to == name) return;
      (void)db::PlaylistRepo(app_.db).rename(*id, stdstr(to));
      reload_playlists();
    });
    connect(menu.addAction(tr("Export as M3U…")), &QAction::triggered, this, [this, id] { export_m3u(*id); });
    connect(menu.addAction(tr("Delete…")), &QAction::triggered, this, [this, id, name] {
      if (QMessageBox::question(this, tr("Delete Playlist"),
                                tr("Delete the playlist “%1”? The songs stay in your library.").arg(name)) != QMessageBox::Yes)
        return;
      (void)db::PlaylistRepo(app_.db).remove(*id);
      reload_playlists();
    });
    menu.addSeparator();
  }
  connect(menu.addAction(tr("New Playlist…")), &QAction::triggered, this, [this] { new_playlist_dialog(); });
  connect(menu.addAction(tr("Import M3U…")), &QAction::triggered, this, &MainWindow::import_m3u);
  menu.exec(global);
}

void MainWindow::move_playlist_rows(std::vector<int> rows, int before) {
  const auto pid = current_playlist();
  if (!pid || !playlist_manual_) return;
  db::PlaylistRepo repo(app_.db);
  auto pl = repo.get(*pid);
  if (!pl || !*pl) return;
  auto items = (*pl)->items;
  // Rows are playlist indices here (reordering is only offered for the unfiltered, unsorted list).
  std::vector<TrackId> moved, rest;
  std::vector<bool> take(items.size(), false);
  for (int r : rows)
    if (r >= 0 && static_cast<std::size_t>(r) < items.size()) take[static_cast<std::size_t>(r)] = true;
  int insert_at = 0;
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (take[i]) moved.push_back(items[i]);
    else {
      if (static_cast<int>(i) < before) ++insert_at;
      rest.push_back(items[i]);
    }
  }
  if (moved.empty()) return;
  rest.insert(rest.begin() + insert_at, moved.begin(), moved.end());
  if (rest == items) return;
  (void)repo.set_items(*pid, rest);
  reload_tracks();
  table_->clearSelection();
  for (std::size_t i = 0; i < moved.size(); ++i)
    table_->selectionModel()->select(model_.index(insert_at + static_cast<int>(i), 0),
                                     QItemSelectionModel::Select | QItemSelectionModel::Rows);
}

void MainWindow::remove_playlist_rows(const std::vector<int>& rows) {
  const auto pid = current_playlist();
  if (!pid || !playlist_manual_ || rows.empty()) return;
  db::PlaylistRepo repo(app_.db);
  auto pl = repo.get(*pid);
  if (!pl || !*pl) return;
  auto items = (*pl)->items;
  std::vector<bool> drop(items.size(), false);
  for (int r : rows)
    if (r >= 0 && static_cast<std::size_t>(r) < playlist_rows_.size() && playlist_rows_[static_cast<std::size_t>(r)] < items.size())
      drop[playlist_rows_[static_cast<std::size_t>(r)]] = true;
  std::vector<TrackId> keep;
  for (std::size_t i = 0; i < items.size(); ++i)
    if (!drop[i]) keep.push_back(items[i]);
  (void)repo.set_items(*pid, keep);
  reload_tracks();
}

void MainWindow::export_m3u(PlaylistId id) {
  auto pl = db::PlaylistRepo(app_.db).get(id);
  if (!pl || !*pl) return;
  const auto ids = playlist_track_ids(id);
  const QString file = QFileDialog::getSaveFileName(this, tr("Export Playlist"), qs((*pl)->name) + ".m3u8",
                                                    tr("M3U playlists (*.m3u8 *.m3u)"));
  if (file.isEmpty()) return;
  QFile out(file);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
    QMessageBox::warning(this, tr("Export Playlist"), out.errorString());
    return;
  }
  QTextStream ts(&out);
  ts << "#EXTM3U\n";
  db::TrackRepo tracks(app_.db);
  for (TrackId tid : ids) {
    auto t = tracks.get(tid);
    if (!t || !*t) continue;
    const auto& tr_ = **t;
    const auto artists = tr_.tags.artists.empty() ? std::string() : tr_.tags.artists.front();
    ts << "#EXTINF:" << std::chrono::duration_cast<std::chrono::seconds>(tr_.audio.duration).count() << ","
       << qs(artists) << " - " << qs(tr_.tags.title) << "\n"
       << from_path(tr_.file.path) << "\n";
  }
  statusBar()->showMessage(tr("Exported %1").arg(QFileInfo(file).fileName()), 4000);
}

void MainWindow::import_m3u() {
  const QString file = QFileDialog::getOpenFileName(this, tr("Import Playlist"), {}, tr("M3U playlists (*.m3u8 *.m3u)"));
  if (file.isEmpty()) return;
  QFile in(file);
  if (!in.open(QIODevice::ReadOnly | QIODevice::Text)) {
    QMessageBox::warning(this, tr("Import Playlist"), in.errorString());
    return;
  }
  const QDir base = QFileInfo(file).absoluteDir();
  db::TrackRepo tracks(app_.db);
  std::vector<TrackId> ids;
  int missing = 0;
  QTextStream ts(&in);
  while (!ts.atEnd()) {
    QString line = ts.readLine().trimmed();
    if (line.isEmpty() || line.startsWith('#')) continue;
    if (line.startsWith("file://")) line = QUrl(line).toLocalFile();
    const QString path = QDir::cleanPath(base.absoluteFilePath(line));
    auto t = tracks.find_by_path(to_path(path));
    if (t && *t) ids.push_back((*t)->id);
    else ++missing;
  }
  db::PlaylistRepo repo(app_.db);
  auto id = repo.create_manual(stdstr(QFileInfo(file).completeBaseName()));
  if (!id) return;
  (void)repo.append_items(*id, ids);
  reload_playlists();
  open_playlist(*id);
  if (missing)
    statusBar()->showMessage(tr("Imported %1 songs; %2 were not found in your library").arg(ids.size()).arg(missing), 8000);
}

// ------------------------------------------------------------ settings

void MainWindow::restore_settings() {
  restoreGeometry(settings_.value("window/geometry").toByteArray());
  restoreState(settings_.value("window/state").toByteArray());
  if (auto s = settings_.value("window/splitter").toByteArray(); !s.isEmpty()) main_split_->restoreState(s);
  if (auto h = settings_.value("table/header").toByteArray(); !h.isEmpty()) {
    table_->horizontalHeader()->restoreState(h);
    // Saved before the heart joined the stars: make room for it.
    if (table_->columnWidth(TrackTableModel::Rating) < kRatingWidth) table_->setColumnWidth(TrackTableModel::Rating, kRatingWidth);
    // restoreState also restores the sort indicator; make our sort state agree with it.
    if (auto f = TrackTableModel::sort_field(table_->horizontalHeader()->sortIndicatorSection())) {
      sort_field_ = *f;
      sort_desc_ = table_->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder;
    }
  }
  apply_audio_settings();
  const int vol = settings_.value("playback/volume", 80).toInt();
  transport_->set_volume_percent(vol);
  app_.engine.set_volume(slider_to_gain(vol));
  filter_action_->setChecked(settings_.value("view/filter_browser", true).toBool());
  {
    Personalization p;
    p.theme = theme_from_name(settings_.value("view/theme", "dark").toString());
    p.accent = QColor(settings_.value("view/accent").toString());
    p.cover_size = settings_.value("view/cover_size", TileGrid::kDefaultCoverSize).toInt();
    p.compact_covers = settings_.value("view/compact_covers", false).toBool();
    p.cover_titles = settings_.value("view/cover_titles", true).toBool();
    p.library_shortcuts = settings_.value("view/library_shortcuts", true).toBool();
    p.sidebar_playlists = settings_.value("view/sidebar_playlists", false).toBool();
    p.hide_featured_artists = settings_.value("view/hide_featured_artists", false).toBool();
    const QString stage = settings_.value("view/stage_layout").toString();
    p.stage_layout = stage == "album"   ? Personalization::StageLayout::CoverAndLyrics
                     : stage == "cover" ? Personalization::StageLayout::CoverOnly
                                        : Personalization::StageLayout::Lyrics;
    p.stage_controls = settings_.value("view/stage_controls", true).toBool();
    prefs_.theme = p.theme;  // main() already applied the theme and accent
    prefs_.accent = p.accent;
    apply_personalization(p, /*theme_too=*/false);
  }
  side_action_->setChecked(settings_.value("view/side_panel", true).toBool());
  filter_->hide();  // no longer part of the layout; it only feeds filters, so it must never draw
  {
    const QString mode = settings_.value("view/mode", "tracks").toString();
    view_selector_->set_mode(mode == "album_tracks" ? ViewMode::AlbumTracks : mode == "covers" ? ViewMode::Covers : mode == "genres" ? ViewMode::Genres : mode == "playlists" ? ViewMode::Playlists : mode == "now_playing" ? ViewMode::NowPlaying : ViewMode::Tracks);
  }
  main_split_->widget(2)->setVisible(side_action_->isChecked());
}

// View ▸ Sort: how artists, albums, genres and playlists are ordered. Each group is a set of
// radio items saved under sort/ in the settings.
void MainWindow::build_sort_menu(QMenu* menu) {
  auto group = [&]<typename E>(const QString& title, const char* key, E& field, std::initializer_list<std::pair<E, QString>> choices) {
    menu->addSection(title);
    field = static_cast<E>(settings_.value(QString("sort/") + key, static_cast<int>(field)).toInt());
    auto* g = new QActionGroup(menu);
    for (const auto& [value, label] : choices) {
      auto* a = menu->addAction(label);
      a->setCheckable(true);
      a->setChecked(value == field);
      g->addAction(a);
      connect(a, &QAction::triggered, this, [this, key, &field, value] {
        field = value;
        settings_.setValue(QString("sort/") + key, static_cast<int>(value));
        artists_stale_ = true;
        reload_playlists();
        reload_all();
      });
    }
  };
  group(tr("Artists"), "artists", artist_sort_,
        {{ArtistSort::NameAsc, tr("Name, A to Z")}, {ArtistSort::NameDesc, tr("Name, Z to A")},
         {ArtistSort::MostTracks, tr("Most songs")}, {ArtistSort::MostAlbums, tr("Most albums")}});
  group(tr("Albums"), "albums", album_sort_,
        {{AlbumSort::ArtistTitle, tr("Artist, then title")}, {AlbumSort::ArtistYear, tr("Artist, then oldest first")},
         {AlbumSort::TitleAsc, tr("Title, A to Z")}, {AlbumSort::TitleDesc, tr("Title, Z to A")},
         {AlbumSort::Newest, tr("Release date, newest first")}, {AlbumSort::Oldest, tr("Release date, oldest first")},
         {AlbumSort::RecentlyAdded, tr("Recently added")}, {AlbumSort::MostPlayed, tr("Most played")},
         {AlbumSort::MostTracks, tr("Most songs")}});
  group(tr("Genres"), "genres", genre_sort_,
        {{GenreSort::Biggest, tr("Biggest first")}, {GenreSort::NameAsc, tr("Name, A to Z")}, {GenreSort::NameDesc, tr("Name, Z to A")}});
  group(tr("Playlists"), "playlists", playlist_sort_,
        {{PlaylistSort::NameAsc, tr("Name, A to Z")}, {PlaylistSort::NameDesc, tr("Name, Z to A")},
         {PlaylistSort::Newest, tr("Newest first")}});
}

// ReplayGain and equalizer settings: QSettings is the source of truth, this pushes it to playback.
void MainWindow::apply_audio_settings() {
  const auto mode = static_cast<ReplayGainMode>(std::clamp(settings_.value("playback/replay_gain", 0).toInt(), 0, 2));
  app_.replay_gain = mode;
  app_.prevent_clipping = settings_.value("playback/prevent_clipping", true).toBool();
  app_.replay_gain_preamp_db = settings_.value("playback/replay_gain_preamp", 0.0).toFloat();
  app_.apply_replay_gain();
  for (auto& [m, action] : rg_mode_actions_) action->setChecked(m == mode);
  {
    const QSignalBlocker block(prevent_clipping_action_);
    prevent_clipping_action_->setChecked(app_.prevent_clipping);
  }
  const auto eq = equalizer_settings();
  app_.engine.set_equalizer(eq.enabled, eq.gains_db, eq.preamp_db);
}

EqualizerSettings MainWindow::equalizer_settings() const {
  EqualizerSettings eq;
  eq.enabled = settings_.value("eq/enabled", false).toBool();
  eq.preamp_db = settings_.value("eq/preamp", 0.0).toFloat();
  eq.preset = stdstr(settings_.value("eq/preset", "Flat").toString());
  const auto gains = settings_.value("eq/gains").toList();
  for (std::size_t b = 0; b < eq.gains_db.size() && b < static_cast<std::size_t>(gains.size()); ++b)
    eq.gains_db[b] = gains[static_cast<qsizetype>(b)].toFloat();
  return eq;
}

void MainWindow::equalizer_dialog() {
  if (equalizer_) {
    equalizer_->raise();
    equalizer_->activateWindow();
    return;
  }
  equalizer_ = new EqualizerDialog(equalizer_settings(),
                                   [this](std::span<float> out) { return app_.engine.recent_samples(out); }, this);
  equalizer_->setAttribute(Qt::WA_DeleteOnClose);
  connect(equalizer_, &EqualizerDialog::changed, this, [this](const EqualizerSettings& eq) {
    settings_.setValue("eq/enabled", eq.enabled);
    settings_.setValue("eq/preamp", static_cast<double>(eq.preamp_db));
    settings_.setValue("eq/preset", qs(eq.preset));
    QVariantList gains;
    for (float g : eq.gains_db) gains.push_back(static_cast<double>(g));
    settings_.setValue("eq/gains", gains);
    app_.engine.set_equalizer(eq.enabled, eq.gains_db, eq.preamp_db);
  });
  equalizer_->show();
}

void MainWindow::save_settings() {
  settings_.setValue("window/geometry", saveGeometry());
  settings_.setValue("window/state", saveState());
  settings_.setValue("window/splitter", main_split_->saveState());
  settings_.setValue("table/header", table_->horizontalHeader()->saveState());
  settings_.setValue("playback/volume", transport_->volume_percent());
  settings_.setValue("view/filter_browser", filter_action_->isChecked());
  {
    const Personalization p = personalization();
    settings_.setValue("view/theme", theme_name(p.theme));
    settings_.setValue("view/accent", p.accent.isValid() ? p.accent.name() : QString());
    settings_.setValue("view/cover_size", p.cover_size);
    settings_.setValue("view/compact_covers", p.compact_covers);
    settings_.setValue("view/cover_titles", p.cover_titles);
    settings_.setValue("view/library_shortcuts", p.library_shortcuts);
    settings_.setValue("view/sidebar_playlists", p.sidebar_playlists);
    settings_.setValue("view/hide_featured_artists", p.hide_featured_artists);
    settings_.setValue("view/stage_layout", p.stage_layout == Personalization::StageLayout::CoverAndLyrics ? "album"
                                            : p.stage_layout == Personalization::StageLayout::CoverOnly    ? "cover"
                                                                                                           : "lyrics");
    settings_.setValue("view/stage_controls", p.stage_controls);
  }
  settings_.setValue("view/side_panel", side_action_->isChecked());
  settings_.setValue("view/mode", view_selector_->mode() == ViewMode::AlbumTracks ? "album_tracks"
                                  : view_selector_->mode() == ViewMode::Covers    ? "covers"
                                  : view_selector_->mode() == ViewMode::Genres    ? "genres"
                                  : view_selector_->mode() == ViewMode::NowPlaying ? "now_playing"
                                  : view_selector_->mode() == ViewMode::Playlists ? "playlists"
                                                                                  : "tracks");
  settings_.sync();
}

void MainWindow::closeEvent(QCloseEvent* e) {
  save_settings();
  library_.cancel();
  app_.controller.stop();
  QMainWindow::closeEvent(e);
}

// ----------------------------------------------------------------- browsing

db::TrackFilter MainWindow::base_filter() const {
  db::TrackFilter f;
  f.search = stdstr(search_->text());
  if (selected_genre_ && view_selector_->mode() == ViewMode::Genres) f.genres = {*selected_genre_};
  if (auto artist = nav_->current_artist()) f.artists = {*artist};
  RuleGroup rules;
  switch (nav_->current_source()) {
    case NavSource::AllMusic: break;
    case NavSource::RecentlyAdded:
      rules.conditions.push_back({RuleField::DateAdded, RuleOp::InLastDays, std::int64_t{30}});
      f.rules = rules;
      break;
    case NavSource::RecentlyPlayed:
      rules.conditions.push_back({RuleField::LastPlayed, RuleOp::InLastDays, std::int64_t{90}});
      f.rules = rules;
      break;
  }
  return f;
}

db::TrackSort MainWindow::current_sort() const {
  if (user_sorted_ || nav_->current_source() == NavSource::AllMusic) return {sort_field_, sort_desc_};
  return {nav_->current_source() == NavSource::RecentlyAdded ? SortField::DateAdded : SortField::LastPlayed, true};
}

void MainWindow::reload_all() {
  reload_playlists();
  if (artists_stale_) {
    artists_stale_ = false;
    db::TrackFilter all;  // the sidebar lists every artist that matches the search, whatever is selected
    all.search = stdstr(search_->text());
    if (auto artists = db::Query(app_.db).artists(all)) {
      if (hide_featured_)
        if (auto leads = db::Query(app_.db).album_artist_names()) {
          std::erase_if(*artists, [&](const ArtistSummary& a) {
            std::string key = a.name;
            for (char& c : key)
              if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            return !leads->contains(key);
          });
        }
      sort_artists(*artists, artist_sort_);
      std::map<std::string, QIcon> icons;
      for (const auto& artist : *artists) {
        db::TrackFilter by_artist = all;
        by_artist.artists = {artist.name};
        if (auto albums = db::Query(app_.db).albums(by_artist))
          for (const auto& album : *albums) {
            if (!album.art) continue;
            const QPixmap image = covers_.get(album.art, 42);
            if (!image.isNull()) { icons.emplace(artist.name, QIcon(image)); break; }
          }
      }
      nav_->set_artists(*artists, icons);
    }
  }
  filter_->set_base(base_filter());
  reload_tracks();
}

db::TrackFilter MainWindow::current_filter() const {
  return base_filter();
}

void MainWindow::set_view_mode(ViewMode mode) {
  switch (mode) {
    case ViewMode::Tracks:
      views_->setCurrentWidget(table_);
      tracks_view_action_->setChecked(true);
      break;
    case ViewMode::AlbumTracks:
      views_->setCurrentWidget(album_tracks_view_);
      album_tracks_view_action_->setChecked(true);
      break;
    case ViewMode::Covers:
      views_->setCurrentWidget(albums_grid_);
      covers_view_action_->setChecked(true);
      break;
    case ViewMode::Genres:
      views_->setCurrentWidget(genres_view_);
      genres_view_action_->setChecked(true);
      break;
    case ViewMode::NowPlaying:
      views_->setCurrentWidget(now_playing_stage_);
      now_playing_view_action_->setChecked(true);
      break;
    case ViewMode::Playlists:
      views_->setCurrentWidget(open_playlist_ ? static_cast<QWidget*>(table_) : playlists_view_);
      playlists_view_action_->setChecked(true);
      break;
  }
  playlist_head_->setVisible(mode == ViewMode::Playlists && open_playlist_);
  if (mode != ViewMode::Playlists && nav_->current_playlist()) nav_->select(NavSource::AllMusic);
  if (mode == ViewMode::Playlists && open_playlist_) nav_->select_playlist(*open_playlist_, /*notify=*/false);
  if (mode != ViewMode::NowPlaying) last_browse_mode_ = mode;
  if (mode != ViewMode::NowPlaying && mode != ViewMode::Playlists) last_library_mode_ = mode;
  reload_tracks();
}

void MainWindow::set_stage_fullscreen(bool fullscreen) {
  if (!fullscreen) {
    if (stage_dialog_) stage_dialog_->close();
    return;
  }
  if (stage_dialog_) return;
  views_->removeWidget(now_playing_stage_);
  auto* dialog = new QDialog(this, Qt::Window);
  dialog->setWindowTitle(tr("BeatHive · Now Playing"));
  dialog->setAttribute(Qt::WA_DeleteOnClose, false);
  auto* layout = new QVBoxLayout(dialog);
  layout->setContentsMargins(0, 0, 0, 0);
  now_playing_stage_->setParent(dialog);
  layout->addWidget(now_playing_stage_);
  now_playing_stage_->show();  // removeWidget() hid it explicitly; without this the dialog stays empty
  stage_dialog_ = dialog;
  now_playing_stage_->set_fullscreen(true);
  connect(dialog, &QDialog::finished, this, [this, dialog] {
    now_playing_stage_->setParent(views_);
    views_->addWidget(now_playing_stage_);
    now_playing_stage_->set_fullscreen(false);
    stage_dialog_ = nullptr;
    if (view_selector_->mode() == ViewMode::NowPlaying) views_->setCurrentWidget(now_playing_stage_);
    dialog->deleteLater();
  });
  dialog->showFullScreen();
}

void MainWindow::reload_genres() {
  db::TrackFilter filter = base_filter();
  filter.genres.clear();
  db::Query q(app_.db);
  auto genres = q.genres(filter);
  genres_ = genres ? std::move(*genres) : std::vector<db::GenreCount>{};
  // Biggest genres first: the long tail of one-off tags sinks to the bottom.
  sort_genres(genres_, genre_sort_);

  if (selected_genre_) {
    auto it = std::find_if(genres_.begin(), genres_.end(), [this](const db::GenreCount& g) {
      return QString::compare(qs(g.name), qs(*selected_genre_), Qt::CaseInsensitive) == 0;
    });
    if (it == genres_.end()) {
      selected_genre_.reset();  // nothing left in it (a search or an artist narrowed it away)
    } else {
      filter.genres = {*selected_genre_};
      auto albums = q.albums(filter);
      const std::size_t album_count = albums ? albums->size() : 0;
      genres_view_->show_genre(qs(it->name), QString("%1 · %2").arg(album_count == 1 ? tr("1 album") : tr("%1 albums").arg(album_count),
                                                                    count_text(static_cast<std::size_t>(it->track_count))));
      return;
    }
  }

  std::vector<TileItem> items;
  items.reserve(genres_.size());
  for (const auto& g : genres_) {
    filter.genres = {g.name};
    auto albums = q.albums(filter);
    TileItem item;
    item.title = g.name.empty() ? tr("[No Genre]") : qs(g.name);
    item.key = qs(g.name);
    std::size_t album_count = 0;
    if (albums) {
      album_count = albums->size();
      std::stable_sort(albums->begin(), albums->end(), [](const AlbumSummary& a, const AlbumSummary& b) { return a.track_count > b.track_count; });
      for (const auto& a : *albums) {
        if (!a.art) continue;
        if (!item.art) item.art = a.art;
        if (std::find(item.mosaic.begin(), item.mosaic.end(), a.art) == item.mosaic.end()) item.mosaic.push_back(a.art);
        if (item.mosaic.size() == 4) break;
      }
    }
    item.subtitle = QString("%1 · %2").arg(album_count == 1 ? tr("1 album") : tr("%1 albums").arg(album_count),
                                          count_text(static_cast<std::size_t>(g.track_count)));
    items.push_back(std::move(item));
  }
  genres_view_->genres_grid()->set_items(std::move(items));
  genres_view_->show_overview();
}

std::vector<TrackId> MainWindow::genre_track_ids(const std::string& genre) {
  db::TrackFilter filter = base_filter();
  filter.genres = {genre};
  auto ids = db::Query(app_.db).tracks(filter, {SortField::Artist, false});
  return ids ? std::move(*ids) : std::vector<TrackId>{};
}

void MainWindow::play_genre(const std::string& genre, bool shuffle) {
  const auto ids = genre_track_ids(genre);
  if (ids.empty()) return;
  app_.controller.set_shuffle(shuffle);
  play_ids(ids, shuffle ? static_cast<int>(QRandomGenerator::global()->bounded(static_cast<quint32>(ids.size()))) : 0);
}

void MainWindow::show_genre_menu(const std::string& genre, const QPoint& global) {
  QMenu menu(this);
  auto* open = menu.addAction(tr("Open"));
  menu.addSeparator();
  auto* play = menu.addAction(tr("Play Genre"));
  auto* shuffle = menu.addAction(tr("Shuffle Genre"));
  auto* next = menu.addAction(tr("Queue Next"));
  auto* queue = menu.addAction(tr("Add to Queue"));
  auto* picked = menu.exec(global);
  if (picked == open) {
    selected_genre_ = genre;
    reload_tracks();
  } else if (picked == play || picked == shuffle) {
    play_genre(genre, picked == shuffle);
  } else if (picked == next) {
    app_.controller.play_next(genre_track_ids(genre));
  } else if (picked == queue) {
    app_.controller.enqueue(genre_track_ids(genre));
  }
}

void MainWindow::reload_albums() {
  auto albums = db::Query(app_.db).albums(current_filter());
  albums_ = albums ? std::move(*albums) : std::vector<AlbumSummary>{};
  sort_albums(albums_, album_sort_);
  if (view_selector_->mode() == ViewMode::Covers || view_selector_->mode() == ViewMode::Genres) {
    std::vector<TileItem> items;
    for (const auto& a : albums_) items.push_back(album_item(a));
    (view_selector_->mode() == ViewMode::Covers ? albums_grid_ : genres_view_->albums_grid())->set_items(std::move(items));
  } else {
    std::vector<AlbumBlock> blocks;
    for (const auto& a : albums_) {
      const TileItem item = album_item(a);
      blocks.push_back({item.title, item.subtitle, a.art, a.track_count});
    }
    album_tracks_view_->set_albums(std::move(blocks));
    album_tracks_view_->set_playback(shown_track_, app_.engine.state());
  }
}

std::vector<TrackId> MainWindow::album_track_ids(const AlbumSummary& album) {
  auto filter = current_filter();
  filter.album_artist = album.key.album_artist;
  filter.album = album.key.album;
  auto ids = db::Query(app_.db).tracks(filter, {SortField::Album, false});
  return ids ? std::move(*ids) : std::vector<TrackId>{};
}

DetailData MainWindow::detail_for(const std::vector<TrackId>& ids, const QString& title, const QString& lead) {
  DetailData d;
  d.title = title;
  for (TrackId id : ids)
    if (const Track* t = cache_.get(id)) d.tracks.push_back(t);
  d.meta = track_meta(lead, d.tracks);
  return d;
}

void MainWindow::play_ids(const std::vector<TrackId>& ids, int start_row) {
  if (ids.empty()) return;
  app_.controller.play_tracks(ids, static_cast<std::size_t>(std::clamp<int>(start_row, 0, static_cast<int>(ids.size()) - 1)));
}

void MainWindow::show_tile_menu(const std::vector<TrackId>& ids, int row, const QPoint& global, const QString& play_label) {
  if (ids.empty()) return;
  const bool one = row >= 0 && row < static_cast<int>(ids.size());
  const std::vector<TrackId> picked_ids = one ? std::vector<TrackId>{ids[static_cast<std::size_t>(row)]} : ids;
  QMenu menu(this);
  auto* play = menu.addAction(play_label);
  auto* next = menu.addAction(tr("Queue Next"));
  auto* queue = menu.addAction(tr("Add to Queue"));
  add_playlist_menu(menu, picked_ids);
  const bool all_loved = std::all_of(picked_ids.begin(), picked_ids.end(), [this](TrackId id) {
    const Track* t = cache_.get(id);
    return t && t->lib.loved;
  });
  auto* love = menu.addAction(all_loved ? tr("Remove Heart") : tr("Heart"));
  menu.addSeparator();
  auto* edit_song = one ? menu.addAction(tr("Edit song metadata…")) : nullptr;
  auto* edit_album = menu.addAction(tr("Edit album metadata…"));
  auto* fix_feat = menu.addAction(tr("Fix Featured Artists…"));
  menu.addSeparator();
  auto* song_cover = one ? menu.addAction(tr("Choose Song Cover…")) : nullptr;
  auto* album_cover = menu.addAction(tr("Choose Album Cover…"));
  auto* online_cover = menu.addAction(tr("Find Album Cover Online…"));
  menu.addSeparator();
  const auto lyrics = add_lyrics_actions(menu, picked_ids);
  auto* picked = menu.exec(global);
  if (!picked) return;  // dismissed (edit_song is null for a whole album, so it would match)
  if (picked == online_cover) return find_cover_online(ids[0]);
  if (picked == song_cover) return choose_cover(picked_ids[0], false);
  if (picked == album_cover) return choose_cover(ids[0], true);
  if (picked == love) return set_loved(picked_ids, !all_loved);
  handle_lyrics_action(picked, lyrics, picked_ids);
  if (picked == play) play_ids(ids, one ? row : 0);
  else if (picked == next) app_.controller.play_next(picked_ids);
  else if (picked == queue) app_.controller.enqueue(picked_ids);
  else if (picked == edit_song) edit_metadata(picked_ids, false);
  else if (picked == edit_album) edit_metadata(ids, true);
  else if (picked == fix_feat) fix_featured_artists_dialog(ids);
}

void MainWindow::reload_tracks() {
  cache_.invalidate();
  auto filter = current_filter();
  playlist_rows_.clear();
  model_.set_reorderable(false);
  if (view_selector_->mode() == ViewMode::Playlists && !open_playlist_) {
    model_.set_ids({});
    reload_playlist_tiles();
    const QString count = playlists_.size() == 1 ? tr("1 playlist") : tr("%1 playlists").arg(playlists_.size());
    if (!library_.scanning()) status_label_->setText(count);
    update_empty_hint();
    return;
  }
  if (const auto pid = current_playlist()) {
    // A playlist shows its own songs: only the search box narrows it, not the sidebar or filters.
    filter = db::TrackFilter{};
    filter.search = stdstr(search_->text());
    auto pl = db::PlaylistRepo(app_.db).get(*pid);
    std::vector<TrackId> items;
    playlist_manual_ = pl && *pl && (*pl)->kind == PlaylistKind::Manual;
    if (pl && *pl) {
      if (playlist_manual_) items = (*pl)->items;
      else if (auto r = db::Query(app_.db).resolve(*(*pl)->rules, std::chrono::floor<std::chrono::seconds>(
                                                                   std::chrono::system_clock::now())))
        items = std::move(*r);
    }
    // Searching or sorting: show the playlist's tracks that match, in the library's order.
    std::vector<TrackId> ids;
    if (!filter.search.empty() || user_sorted_) {
      std::unordered_map<std::int64_t, std::vector<std::size_t>> where;
      for (std::size_t i = 0; i < items.size(); ++i) where[items[i].value].push_back(i);
      if (auto matching = db::Query(app_.db).tracks(filter, current_sort()))
        for (TrackId id : *matching)
          if (auto w = where.find(id.value); w != where.end())
            for (std::size_t i : w->second) {
              ids.push_back(id);
              playlist_rows_.push_back(i);
            }
    } else {
      ids = items;
      for (std::size_t i = 0; i < items.size(); ++i) playlist_rows_.push_back(i);
      model_.set_reorderable(playlist_manual_);
    }
    model_.set_ids(std::move(ids));
    model_.set_now_playing(shown_track_);
    std::chrono::milliseconds total{0};
    for (TrackId id : model_.ids())
      if (const Track* t = cache_.get(id)) total += t->audio.duration;
    const auto total_min = std::chrono::duration_cast<std::chrono::minutes>(total).count();
    QString status = count_text(model_.ids().size());
    if (total_min > 0) status += total_min >= 60 ? tr(" · %1 h %2 min").arg(total_min / 60).arg(total_min % 60)
                                                 : tr(" · %1 min").arg(total_min);
    if (!library_.scanning()) status_label_->setText(status);
    if (pl && *pl) {
      QString meta = count_text(items.size());
      if (total_min > 0 && filter.search.empty())
        meta += total_min >= 60 ? tr(" · %1 h %2 min").arg(total_min / 60).arg(total_min % 60) : tr(" · %1 min").arg(total_min);
      if (!playlist_manual_) meta += tr(" · smart playlist");
      playlist_head_->set_playlist(qs((*pl)->name), meta);
    } else {
      close_playlist();  // deleted meanwhile
      return;
    }
    update_empty_hint();
    return;
  }
  const bool limited = nav_->current_source() != NavSource::AllMusic;
  const std::optional<int> limit = limited ? std::optional<int>(kRecentLimit) : std::nullopt;

  db::Query q(app_.db);
  auto ids = q.tracks(filter, current_sort(), limit);
  model_.set_ids(ids ? std::move(*ids) : std::vector<TrackId>{});
  model_.set_now_playing(shown_track_);

  QString status = count_text(model_.ids().size());
  if (!limited)
    if (auto s = q.summary(filter)) {
      const auto total_min = std::chrono::duration_cast<std::chrono::minutes>(s->total_duration).count();
      status += total_min >= 60 * 24 ? tr(" · %1 days").arg(static_cast<double>(total_min) / (60 * 24), 0, 'f', 1)
                : total_min >= 60    ? tr(" · %1 h %2 min").arg(total_min / 60).arg(total_min % 60)
                                     : tr(" · %1 min").arg(total_min);
    }
  if (view_selector_->mode() == ViewMode::Genres) {
    reload_genres();
    if (!selected_genre_) status = genres_.size() == 1 ? tr("1 genre") : tr("%1 genres").arg(genres_.size());
  }
  if (view_selector_->mode() == ViewMode::Covers || view_selector_->mode() == ViewMode::AlbumTracks ||
      (view_selector_->mode() == ViewMode::Genres && selected_genre_)) {
    reload_albums();
    const auto n = albums_.size();
    status = (n == 1 ? tr("1 album") : tr("%1 albums").arg(n)) + " · " + status;
  }
  if (!library_.scanning()) status_label_->setText(status);
  update_empty_hint();
}

void MainWindow::update_empty_hint() {
  // The playlists overview has its own heading and New Playlist button, so no overlay there.
  const bool overview = view_selector_->mode() == ViewMode::Playlists && !open_playlist_;
  const bool empty = !overview && model_.ids().empty() && view_selector_->mode() != ViewMode::NowPlaying;
  if (empty) {
    bool has_folders = false;
    if (auto f = db::FolderRepo(app_.db).list()) has_folders = !f->empty();
    const bool searching = !search_->text().isEmpty();
    empty_title_->setText(!has_folders ? tr("Welcome to BeatHive")
                          : searching  ? tr("No matches")
                          : current_playlist() ? tr("This playlist is empty")
                          : library_.scanning() ? tr("Scanning your music…")
                                                : tr("Nothing here yet"));
    empty_hint_->setText(!has_folders ? tr("Add the folder where your music lives and BeatHive will scan it.\n"
                                           "You can change folders any time under File ▸ Library Folders…")
                         : searching  ? tr("No tracks match your search.")
                         : current_playlist() ? tr("Drag songs here from your library, or right-click songs ▸ Add to Playlist.")
                         : library_.scanning() ? tr("Tracks will appear here as they are found.")
                                               : tr("No tracks to show here."));
    empty_add_->setVisible(!has_folders && !current_playlist());
    empty_state_->setGeometry(empty_state_->parentWidget()->rect());
    empty_state_->raise();
  }
  empty_state_->setVisible(empty);
}

bool MainWindow::eventFilter(QObject* o, QEvent* e) {
  if (o == empty_state_->parentWidget() && e->type() == QEvent::Resize)
    empty_state_->setGeometry(empty_state_->parentWidget()->rect());
  return QMainWindow::eventFilter(o, e);
}

// ------------------------------------------------------------------ playback

void MainWindow::play_row(int row) {
  if (row < 0) return;
  app_.controller.play_tracks(model_.ids(), static_cast<std::size_t>(row));
}

std::vector<TrackId> MainWindow::selected_ids() const {
  std::vector<int> rows;
  for (auto& i : table_->selectionModel()->selectedRows()) rows.push_back(i.row());
  std::sort(rows.begin(), rows.end());
  std::vector<TrackId> out;
  for (int r : rows) out.push_back(model_.id_at(r));
  return out;
}

std::vector<int> MainWindow::selected_rows() const {
  std::vector<int> rows;
  for (auto& i : table_->selectionModel()->selectedRows()) rows.push_back(i.row());
  std::sort(rows.begin(), rows.end());
  return rows;
}

void MainWindow::show_track_menu(const QPoint& pos) {
  auto idx = table_->indexAt(pos);
  if (idx.isValid() && !table_->selectionModel()->isRowSelected(idx.row()))
    table_->selectRow(idx.row());
  auto ids = selected_ids();
  if (ids.empty()) return;

  QMenu menu(this);
  auto* play = menu.addAction(tr("Play"));
  auto* next = menu.addAction(tr("Queue Next"));
  auto* queue = menu.addAction(tr("Add to Queue"));
  add_playlist_menu(menu, ids);
  const bool all_loved = std::all_of(ids.begin(), ids.end(), [this](TrackId id) {
    const Track* t = cache_.get(id);
    return t && t->lib.loved;
  });
  auto* love = menu.addAction(all_loved ? tr("Remove Heart") : tr("Heart"));
  QAction* remove_from_playlist = nullptr;
  if (current_playlist() && playlist_manual_) remove_from_playlist = menu.addAction(tr("Remove from Playlist"));
  menu.addSeparator();
  auto* edit = menu.addAction(tr("Edit song metadata…"));
  auto* fix_feat = menu.addAction(tr("Fix Featured Artists…"));
  menu.addSeparator();
  auto* show = menu.addAction(tr("Show in File Manager"));
  show->setEnabled(ids.size() == 1);
  menu.addSeparator();
  auto* song_cover = menu.addAction(tr("Choose Song Cover…"));
  auto* album_cover = menu.addAction(tr("Choose Album Cover…"));
  song_cover->setEnabled(ids.size() == 1);
  album_cover->setEnabled(ids.size() == 1);
  auto* online_cover = menu.addAction(tr("Find Album Cover Online…"));
  online_cover->setEnabled(ids.size() == 1);
  menu.addSeparator();
  const auto lyrics = add_lyrics_actions(menu, ids);

  auto* picked = menu.exec(table_->viewport()->mapToGlobal(pos));
  if (!picked) return;
  if (picked == remove_from_playlist) return remove_playlist_rows(selected_rows());
  if (picked == love) return set_loved(ids, !all_loved);
  if (picked == song_cover) return choose_cover(ids[0], false);
  if (picked == album_cover) return choose_cover(ids[0], true);
  if (picked == online_cover) return find_cover_online(ids[0]);
  handle_lyrics_action(picked, lyrics, ids);
  if (picked == play) {
    if (ids.size() == 1) play_row(idx.row());  // single track: play it within the whole list
    else app_.controller.play_tracks(ids);
  } else if (picked == next) {
    app_.controller.play_next(ids);
  } else if (picked == queue) {
    app_.controller.enqueue(ids);
  } else if (picked == show) {
    if (const Track* t = cache_.get(ids[0]))
      QDesktopServices::openUrl(QUrl::fromLocalFile(from_path(t->file.path.parent_path())));
  } else if (picked == edit) edit_metadata(ids, false);
  else if (picked == fix_feat) fix_featured_artists_dialog(ids);
}

std::vector<Track> MainWindow::album_tracks(const Track& t) {
  // Every song of the album, whatever the search or sidebar shows.
  const AlbumKey album = album_key_of(t);
  std::vector<Track> tracks;
  db::TrackFilter f;
  f.album_artist = album.album_artist;
  f.album = album.album;
  if (auto ids = db::Query(app_.db).tracks(f, {SortField::Album, false}))
    for (TrackId id : *ids)
      if (const Track* x = cache_.get(id)) tracks.push_back(*x);
  if (tracks.empty()) tracks.push_back(t);
  return tracks;
}

void MainWindow::choose_cover(TrackId track, bool whole_album) {
  const Track* t = cache_.get(track);
  if (!t) return;
  const AlbumKey album = album_key_of(*t);
  std::vector<Track> tracks = whole_album ? album_tracks(*t) : std::vector<Track>{*t};

  db::CoverRepo choices(app_.db);
  const auto album_choice = choices.album_choice(album);
  const auto track_choice = choices.track_choice(track);
  const bool has_choice = whole_album ? (album_choice && *album_choice) : (track_choice && *track_choice);
  ArtId current = t->art;
  if (whole_album) {
    if (album_choice && *album_choice) current = **album_choice;
    else if (auto scanned = choices.scanned_art(tracks.front().id); scanned && *scanned) current = **scanned;
  }

  auto candidates = library::cover_candidates(app_.db, tracks, album);
  if (!candidates) {
    QMessageBox::warning(this, tr("Choose Cover"), tr("Couldn't look for covers: %1").arg(qs(candidates.error().message)));
    return;
  }
  const QString what = whole_album ? (album.album.empty() ? tr("this album") : qs(album.album))
                                   : (t->tags.title.empty() ? from_path(t->file.path.stem()) : qs(t->tags.title));
  CoverPickerDialog picker(covers_, what, std::move(*candidates), current, has_choice,
                           [this, album](const QString& path, QString& error) -> std::optional<library::CoverCandidate> {
                             auto added = library::add_cover_image(app_.db, album, to_path(path));
                             if (added) return *added;
                             error = qs(added.error().message);
                             return std::nullopt;
                           },
                           [this, album, &tracks](ArtId art, QString& error) -> std::optional<std::vector<library::CoverCandidate>> {
                             if (auto r = library::remove_cover_image(app_.db, album, art); !r) {
                               error = qs(r.error().message);
                               return std::nullopt;
                             }
                             auto fresh = library::cover_candidates(app_.db, tracks, album);
                             if (!fresh) {
                               error = qs(fresh.error().message);
                               return std::nullopt;
                             }
                             return std::move(*fresh);
                           },
                           this);
  if (picker.exec() != QDialog::Accepted) {
    if (picker.removed_any()) {  // a removed image may have been the cover in use
      cache_.invalidate();
      stage_track_ = {};
      reload_all();
      sync_playback();
    }
    return;
  }
  const ArtId pick = picker.use_default() ? ArtId{} : picker.picked();
  auto saved = whole_album ? choices.set_album_choice(album, pick) : choices.set_track_choice(track, pick);
  if (!saved) {
    QMessageBox::warning(this, tr("Choose Cover"), tr("Couldn't save the cover: %1").arg(qs(saved.error().message)));
    return;
  }
  cache_.invalidate();
  stage_track_ = {};  // the stage reloads its cover only when the track changes
  reload_all();
  sync_playback();
}

void MainWindow::find_cover_online(TrackId track) {
  const Track* t = cache_.get(track);
  if (!t) return;
  const AlbumKey album = album_key_of(*t);
  if (album.album.empty()) {
    QMessageBox::information(this, tr("Find Album Cover Online"), tr("This song has no album name to search for."));
    return;
  }
  std::string artist = album.album_artist.empty() ? t->tags.artist_display() : album.album_artist;
  const std::vector<Track> tracks = album_tracks(*t);
  const QString title = qs(album.album);

  QProgressDialog progress(tr("Looking for the cover of “%1”…").arg(title), tr("Cancel"), 0, 0, this);
  progress.setWindowTitle(tr("Find Album Cover Online"));
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(0);
  QByteArray image;
  QString found_title, error;
  QEventLoop loop;
  connect(&online_covers_, &OnlineCoverService::found, &loop, [&](const QByteArray& bytes, const QString& name) {
    image = bytes;
    found_title = name;
    loop.quit();
  });
  connect(&online_covers_, &OnlineCoverService::failed, &loop, [&](const QString& message) {
    error = message;
    loop.quit();
  });
  connect(&progress, &QProgressDialog::canceled, &loop, [&] {
    online_covers_.cancel();
    loop.quit();
  });
  online_covers_.find(qs(artist), title);
  loop.exec();
  online_covers_.disconnect(&loop);
  progress.close();
  if (image.isEmpty()) {
    if (!error.isEmpty()) QMessageBox::information(this, tr("Find Album Cover Online"), error);
    return;
  }

  QImage decoded;
  decoded.loadFromData(image);
  if (decoded.isNull()) {
    QMessageBox::warning(this, tr("Find Album Cover Online"), tr("The downloaded file isn't a usable image."));
    return;
  }

  QDialog dialog(this);
  dialog.setWindowTitle(tr("Find Album Cover Online"));
  auto* layout = new QVBoxLayout(&dialog);
  auto* picture = new QLabel(&dialog);
  picture->setAlignment(Qt::AlignCenter);
  picture->setPixmap(QPixmap::fromImage(decoded.scaled(360, 360, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
  layout->addWidget(picture);
  auto* caption = new QLabel(tr("<b>%1</b><br>%2 × %3 · from MusicBrainz and the Cover Art Archive")
                                 .arg(found_title.toHtmlEscaped()).arg(decoded.width()).arg(decoded.height()), &dialog);
  caption->setAlignment(Qt::AlignCenter);
  caption->setWordWrap(true);
  layout->addWidget(caption);
  auto* hint = new QLabel(tr("<b>Embed</b> writes the picture into the %n song(s) of this album (the files are modified). "
                             "<b>Add as Option</b> only keeps it as one of the album's cover choices.", nullptr,
                             static_cast<int>(tracks.size())), &dialog);
  hint->setWordWrap(true);
  layout->addWidget(hint);
  auto* buttons = new QDialogButtonBox(&dialog);
  auto* embed_button = buttons->addButton(tr("Embed in Songs"), QDialogButtonBox::AcceptRole);
  auto* option_button = buttons->addButton(tr("Add as Option"), QDialogButtonBox::ActionRole);
  buttons->addButton(QDialogButtonBox::Cancel);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  enum class Choice { None, Embed, Option } choice = Choice::None;
  connect(embed_button, &QPushButton::clicked, &dialog, [&] { choice = Choice::Embed; dialog.accept(); });
  connect(option_button, &QPushButton::clicked, &dialog, [&] { choice = Choice::Option; dialog.accept(); });
  dialog.exec();
  if (choice == Choice::None) return;

  // JPEG and PNG go in as downloaded; anything else is re-encoded as JPEG.
  QByteArray bytes = image;
  QString mime = QStringLiteral("image/jpeg"), extension = QStringLiteral("jpg");
  {
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    const QByteArray format = QImageReader(&buffer).format();
    if (format == "png") mime = QStringLiteral("image/png"), extension = QStringLiteral("png");
    else if (format != "jpeg") {
      bytes.clear();
      QBuffer out(&bytes);
      out.open(QIODevice::WriteOnly);
      decoded.save(&out, "JPG", 92);
    }
  }

  if (choice == Choice::Option) {
    // Kept in the app's data folder (not a cache) because the album's choices point at the file.
    const QString dir = from_path(app_.data_dir / "online-covers");
    const QString name = qs(content_hash(std::vector<unsigned char>(bytes.begin(), bytes.end()))) + "." + extension;
    const QString file = QDir(dir).filePath(name);
    if (!QFileInfo::exists(file)) {
      QSaveFile out(file);
      if (!QDir().mkpath(dir) || !out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit()) {
        QMessageBox::warning(this, tr("Find Album Cover Online"), tr("Couldn't save the picture to %1.").arg(dir));
        return;
      }
    }
    auto added = library::add_cover_image(app_.db, album, to_path(file));
    if (!added) {
      QMessageBox::warning(this, tr("Find Album Cover Online"), tr("Couldn't add the cover: %1").arg(qs(added.error().message)));
      return;
    }
    statusBar()->showMessage(tr("Cover added to the choices of “%1”.").arg(title), 5000);
    choose_cover(track, true);  // so it can be picked right away
    return;
  }

  tags::CoverArt cover;
  cover.data.assign(bytes.begin(), bytes.end());
  cover.mime_type = mime.toStdString();
  db::TrackRepo repo(app_.db);
  auto art = db::ArtRepo(app_.db).get_or_create(content_hash(cover.data), "embedded:" + to_utf8(tracks.front().file.path));
  if (!art) {
    QMessageBox::critical(this, tr("Save failed"), tr("Could not register the artwork: %1").arg(qs(art.error().message)));
    return;
  }
  const auto busy = tracks_in_playback();  // the playing song gets a whole new file, not a rewrite
  db::CoverRepo choices(app_.db);
  int saved = 0;
  for (const Track& trk : tracks) {
    TagData write = trk.tags;
    write.has_embedded_art = true;
    if (auto r = tags::write_tags(trk.file.path, write, cover, busy.contains(trk.id.value)); !r) {
      QMessageBox::critical(this, tr("Save failed"), tr("Could not write the cover into %1: %2")
                                                          .arg(from_path(trk.file.path.filename()), qs(r.error().message)));
      break;
    }
    if (auto r = repo.update_tags(trk.id, write); !r) {
      QMessageBox::critical(this, tr("Save failed"), tr("Could not update the library entry for %1: %2")
                                                          .arg(from_path(trk.file.path.filename()), qs(r.error().message)));
      break;
    }
    (void)repo.set_art(trk.id, *art);
    (void)choices.set_track_choice(trk.id, ArtId{});  // the cover written into the files is what should show
    ++saved;
  }
  (void)choices.set_album_choice(album, ArtId{});
  cache_.invalidate();
  covers_.clear();
  stage_track_ = {};
  reload_all();
  sync_playback();
  if (saved > 0) statusBar()->showMessage(tr("Cover embedded in %1 song(s).").arg(saved), 5000);
}

std::pair<QAction*, QAction*> MainWindow::add_lyrics_actions(QMenu& menu, const std::vector<TrackId>& ids) {
  int with = 0, without = 0;
  for (TrackId id : ids)
    if (const Track* t = cache_.get(id)) (lyrics_.has_lyrics(t->file.path) ? with : without)++;
  const bool one = ids.size() == 1;
  auto* find = menu.addAction(one || without == 1 ? tr("Find Lyrics Online") : tr("Find Lyrics Online (%1 songs)").arg(without));
  find->setEnabled(without > 0);
  find->setToolTip(tr("Searches lrclib.net and saves the lyrics next to each song"));
  auto* remove = menu.addAction(one || with == 1 ? tr("Remove Lyric File") : tr("Remove Lyric Files (%1)").arg(with));
  remove->setEnabled(with > 0);
  return {find, remove};
}

void MainWindow::handle_lyrics_action(QAction* picked, const std::pair<QAction*, QAction*>& actions, const std::vector<TrackId>& ids) {
  if (!picked || (picked != actions.first && picked != actions.second)) return;
  std::vector<Track> tracks;
  for (TrackId id : ids)
    if (const Track* t = cache_.get(id)) tracks.push_back(*t);
  if (picked == actions.first) {
    std::vector<const Track*> wanted;
    for (const Track& t : tracks)
      if (!lyrics_.has_lyrics(t.file.path)) wanted.push_back(&t);
    lyrics_.fetch(wanted);
    return;
  }
  int removed = 0;
  bool current = false;
  for (const Track& t : tracks) {
    removed += lyrics_.remove(t.file.path);
    current = current || t.id == stage_track_;
  }
  if (current) now_playing_stage_->reload_lyrics();
  statusBar()->showMessage(removed == 1 ? tr("Moved 1 lyric file to the trash.") : tr("Moved %1 lyric files to the trash.").arg(removed), 5000);
}

void MainWindow::edit_metadata(const std::vector<TrackId>& ids, bool album) {
  if (ids.empty()) return;
  const Track* first = cache_.get(ids.front());
  if (!first) return;
  TagData tags = first->tags;
  // `first` points into the cache, which may be cleared while the dialog runs its event loop.
  const std::filesystem::path first_path = first->file.path;
  first = nullptr;
  QDialog dialog(this);
  dialog.setWindowTitle(album ? tr("Edit album metadata") : tr("Edit song metadata"));
  auto* layout = new QFormLayout(&dialog);
  auto add = [&](const QString& label, const QString& value) {
    auto* field = new QLineEdit(value, &dialog);
    layout->addRow(label, field);
    return field;
  };
  auto* title = album ? nullptr : add(tr("Title"), qs(tags.title));
  auto* artist = add(album ? tr("Artist(s) (apply to all tracks)") : tr("Artist(s)"), qs(text::join(tags.artists, "; ")));
  auto* album_name = add(tr("Album"), qs(tags.album));
  auto* album_artist = add(tr("Album artist(s)"), qs(text::join(tags.album_artists, "; ")));
  auto* genre = add(tr("Genre(s)"), qs(text::join(tags.genres, "; ")));
  auto* composer = album ? nullptr : add(tr("Composer(s)"), qs(text::join(tags.composers, "; ")));
  auto* comment = album ? nullptr : add(tr("Comment"), qs(tags.comment));
  auto* trackno = album ? nullptr : add(tr("Track number / total"), tags.track_no ? QString::number(*tags.track_no) + (tags.track_total ? "/" + QString::number(*tags.track_total) : "") : "");
  auto* discno = album ? nullptr : add(tr("Disc number / total"), tags.disc_no ? QString::number(*tags.disc_no) + (tags.disc_total ? "/" + QString::number(*tags.disc_total) : "") : "");
  auto* year = add(tr("Year"), tags.year ? QString::number(*tags.year) : "");
  QString cover_path;
  {
    auto* cover_btn = new QPushButton(tr("Choose cover image…"), &dialog);
    layout->addRow(tr("Artwork"), cover_btn);
    // Capture the button by value: it's a local pointer that is gone by the time the button is
    // clicked (capturing it by reference made setText() write through garbage and crash).
    connect(cover_btn, &QPushButton::clicked, &dialog, [&dialog, &cover_path, cover_btn, this] {
      QFileDialog picker(&dialog, tr("Choose cover image"));
      picker.setFileMode(QFileDialog::ExistingFile);
      picker.setNameFilter(tr("Images (*.jpg *.jpeg *.png *.webp)"));
      // A nested native picker can close its modal parent on some desktop platforms.
      picker.setOption(QFileDialog::DontUseNativeDialog);
      if (picker.exec() == QDialog::Accepted && !picker.selectedFiles().isEmpty()) {
        cover_path = picker.selectedFiles().front();
        cover_btn->setText(QFileInfo(cover_path).fileName());
      }
    });
  }
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
  layout->addRow(buttons);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  if (dialog.exec() != QDialog::Accepted) return;
  auto split = [](const QString& s) { std::vector<std::string> v; for (const auto& p : s.split(';', Qt::SkipEmptyParts)) { auto x=p.trimmed(); if(!x.isEmpty()) v.push_back(x.toUtf8().toStdString()); } return v; };
  auto number_pair = [](QLineEdit* f, std::optional<int>& n, std::optional<int>& total) { if (!f) return; auto p=f->text().split('/'); bool ok=false; int x=p[0].trimmed().toInt(&ok); n=ok ? std::optional<int>(x) : std::nullopt; total.reset(); if(p.size()>1){x=p[1].trimmed().toInt(&ok);if(ok)total=x;} };
  if (title) tags.title=title->text().toUtf8().toStdString();
  tags.artists=split(artist->text());
  tags.album=album_name->text().toUtf8().toStdString();
  tags.album_artists=split(album_artist->text()); tags.genres=split(genre->text());
  if (composer) tags.composers=split(composer->text());
  if (comment) tags.comment=comment->text().toUtf8().toStdString();
  number_pair(trackno,tags.track_no,tags.track_total); number_pair(discno,tags.disc_no,tags.disc_total);
  bool ok=false; int y=year->text().toInt(&ok); tags.year=ok?std::optional<int>(y):std::nullopt;
  std::optional<tags::CoverArt> cover;
  if (!cover_path.isEmpty()) {
    QFile f(cover_path);
    if (!f.open(QIODevice::ReadOnly)) { QMessageBox::critical(this, tr("Artwork error"), tr("Could not read the image.")); return; }
    const auto bytes = f.readAll();
    QImage image;
    if (!image.loadFromData(bytes)) { QMessageBox::critical(this, tr("Artwork error"), tr("The selected file is not a supported image.")); return; }
    tags::CoverArt c;
    c.data.assign(bytes.begin(), bytes.end());
    c.mime_type = cover_path.endsWith(".png", Qt::CaseInsensitive) ? "image/png"
                  : cover_path.endsWith(".webp", Qt::CaseInsensitive) ? "image/webp" : "image/jpeg";
    cover = std::move(c);
  }
  db::TrackRepo repo(app_.db);
  ArtId cover_id{};
  if (cover) {
    auto art = db::ArtRepo(app_.db).get_or_create(content_hash(cover->data), "embedded:" + to_utf8(first_path));
    if (!art) {
      QMessageBox::critical(this, tr("Save failed"), tr("Could not register the selected artwork: %1").arg(qs(art.error().message)));
      return;
    }
    cover_id = *art;
    tags.has_embedded_art = true;
  }
  // The song playing and the one decoded ahead of it are open in the player: give those a whole new
  // file instead of rewriting them under the decoder (which skips or crackles when the tag resizes).
  const auto busy = tracks_in_playback();
  int saved = 0;
  for (TrackId id : ids) {
    const Track* trk=cache_.get(id); if(!trk) continue;
    TagData write = tags;
    if(album) { write.title=trk->tags.title; write.composers=trk->tags.composers; write.comment=trk->tags.comment; write.track_no=trk->tags.track_no; write.track_total=trk->tags.track_total; write.disc_no=trk->tags.disc_no; write.disc_total=trk->tags.disc_total; }
    auto result = tags::write_tags(trk->file.path, write, cover, busy.contains(id.value));
    if (!result) {
      QMessageBox::critical(this, tr("Save failed"), tr("Could not write metadata for %1: %2").arg(from_path(trk->file.path.filename()), qs(result.error().message)));
      break;
    }
    auto updated = repo.update_tags(id, write);
    if (!updated) {
      QMessageBox::critical(this, tr("Save failed"), tr("Could not update the library entry for %1: %2").arg(from_path(trk->file.path.filename()), qs(updated.error().message)));
      break;
    }
    if (cover_id) {
      auto art_updated = repo.set_art(id, cover_id);
      if (!art_updated) {
        QMessageBox::critical(this, tr("Save failed"), tr("Could not update artwork for %1: %2").arg(from_path(trk->file.path.filename()), qs(art_updated.error().message)));
        break;
      }
      // A cover written into the files is what the user wants to see: drop any earlier pick.
      db::CoverRepo choices(app_.db);
      (void)choices.set_track_choice(id, ArtId{});
      if (album) (void)choices.set_album_choice(album_key_of(*trk), ArtId{});
    }
    ++saved;
  }
  cache_.invalidate(); covers_.clear(); reload_all();
  if (saved > 0) statusBar()->showMessage(tr("Metadata saved for %1 track(s).").arg(saved), 5000);
}

void MainWindow::fix_featured_artists_dialog(std::vector<TrackId> ids) {
  if (ids.empty()) {
    auto all = db::Query(app_.db).tracks(db::TrackFilter{});
    if (!all) {
      QMessageBox::critical(this, tr("Fix Featured Artists"), tr("Could not read the library: %1").arg(qs(all.error().message)));
      return;
    }
    ids = std::move(*all);
  }
  // Copy what we need: cache_ pointers don't survive the dialog's event loop.
  struct Change {
    Track track;
    TagData fixed;
  };
  std::vector<Change> changes;
  db::TrackRepo repo(app_.db);
  constexpr std::size_t kChunk = 500;
  for (std::size_t i = 0; i < ids.size(); i += kChunk) {
    std::vector<TrackId> chunk(ids.begin() + static_cast<std::ptrdiff_t>(i),
                               ids.begin() + static_cast<std::ptrdiff_t>(std::min(ids.size(), i + kChunk)));
    auto rows = repo.get_many(chunk);
    if (!rows) continue;
    for (auto& t : *rows) {
      TagData fixed = t.tags;
      if (fix_featured_artists(fixed)) changes.push_back({std::move(t), std::move(fixed)});
    }
  }
  if (changes.empty()) {
    QMessageBox::information(this, tr("Fix Featured Artists"),
                             tr("No artist names with \"ft.\", \"feat.\" or \"featuring\" were found."));
    return;
  }

  QDialog dialog(this);
  dialog.setWindowTitle(tr("Fix Featured Artists"));
  dialog.resize(760, 440);
  auto* layout = new QVBoxLayout(&dialog);
  auto* intro = new QLabel(tr("These tracks list a guest inside the artist name. Each guest will become a separate "
                              "artist, and the album artist is set to the main artist so the album stays together. "
                              "The changes are written to the music files."), &dialog);
  intro->setWordWrap(true);
  layout->addWidget(intro);
  auto* list = new QTreeWidget(&dialog);
  list->setRootIsDecorated(false);
  list->setHeaderLabels({tr("Title"), tr("Artist now"), tr("Artists after"), tr("Album artist after")});
  for (const auto& c : changes)
    new QTreeWidgetItem(list, {qs(c.track.tags.title.empty() ? to_utf8(c.track.file.path.filename()) : c.track.tags.title),
                               qs(c.track.tags.artist_display()), qs(c.fixed.artist_display()),
                               qs(text::join(c.fixed.album_artists))});
  for (int col = 0; col < 4; ++col) list->resizeColumnToContents(col);
  layout->addWidget(list, 1);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
  buttons->addButton(changes.size() == 1 ? tr("Fix 1 Track") : tr("Fix %1 Tracks").arg(changes.size()), QDialogButtonBox::AcceptRole);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  if (dialog.exec() != QDialog::Accepted) return;

  const auto busy = tracks_in_playback();
  int saved = 0;
  QStringList failed;
  for (const auto& c : changes) {
    auto written = tags::write_tags(c.track.file.path, c.fixed, std::nullopt, busy.contains(c.track.id.value));
    auto updated = written ? repo.update_tags(c.track.id, c.fixed) : Result<void>{};
    if (!written || !updated) {
      failed << QStringLiteral("%1: %2").arg(from_path(c.track.file.path.filename()),
                                             qs(!written ? written.error().message : updated.error().message));
      continue;
    }
    ++saved;
  }
  cache_.invalidate();
  reload_all();
  if (!failed.isEmpty())
    QMessageBox::warning(this, tr("Fix Featured Artists"),
                         tr("%1 track(s) fixed, %2 could not be saved:\n\n%3").arg(saved).arg(failed.size()).arg(failed.mid(0, 10).join('\n')));
  statusBar()->showMessage(tr("Fixed featured artists on %1 track(s).").arg(saved), 5000);
}

void MainWindow::show_header_menu(const QPoint& pos) {
  QMenu menu(this);
  for (int c = 0; c < TrackTableModel::ColumnCount; ++c) {
    auto* a = menu.addAction(TrackTableModel::column_title(c));
    a->setCheckable(true);
    a->setChecked(!table_->isColumnHidden(c));
    connect(a, &QAction::toggled, this, [this, c](bool on) { table_->setColumnHidden(c, !on); });
  }
  menu.exec(table_->horizontalHeader()->mapToGlobal(pos));
}

void MainWindow::sync_playback() {
  auto snap = app_.controller.snapshot();
  queue_model_.set_snapshot(snap);
  if (snap.now_playing)
    if (int row = queue_model_.row_of_entry(*snap.now_playing); row >= 0)
      queue_view_->scrollTo(queue_model_.index(row, 0), QAbstractItemView::PositionAtTop);  // what's next, below

  auto now = app_.controller.now_playing();
  shown_track_ = now ? now->track : TrackId{};
  model_.set_now_playing(shown_track_);
  const Track* t = shown_track_ ? cache_.get(shown_track_) : nullptr;
  if (stage_track_ != shown_track_) {
    now_playing_stage_->set_track(t);
    stage_track_ = shown_track_;
  }
  if (t && shown_track_ != lastfm_announced_track_) {
    lastfm_announced_track_ = shown_track_;
    lastfm_.send_now_playing(*t);
  }
  now_playing_->show_track(t);
  transport_->set_cover(t && t->art ? covers_.get(t->art, static_cast<int>(transport_->cover_side() * devicePixelRatioF())) : QPixmap());
  queue_count_->setText(snap.entries.empty() ? QString() : count_text(snap.entries.size()));

  const auto state = app_.engine.state();
  album_tracks_view_->set_playback(shown_track_, state);
  albums_grid_->set_playback(shown_track_, state);
  genres_view_->albums_grid()->set_playback(shown_track_, state);
  if (const auto position = app_.engine.position()) now_playing_stage_->set_position(position->position, state);
  else now_playing_stage_->set_position(std::chrono::milliseconds{0}, state);
  transport_->set_state(state);
  transport_->set_shuffle(snap.shuffle);
  transport_->set_repeat(snap.repeat);
  transport_->set_loved(t != nullptr, t && t->lib.loved);
  if (t) {
    const QString title = t->tags.title.empty() ? from_path(t->file.path.stem()) : qs(t->tags.title);
    transport_->set_title(title, qs(t->tags.artist_display()));
    setWindowTitle(QString("%1 – %2 · BeatHive").arg(title, qs(t->tags.artist_display())));
  } else {
    lastfm_announced_track_ = {};
    transport_->set_title({}, {});
    transport_->clear_position();
    setWindowTitle("BeatHive");
  }
#ifdef BH_HAS_MPRIS
  if (mpris_) {
    const auto position = app_.engine.position();
    mpris_->update(t, state, position ? position->position : std::chrono::milliseconds{0},
                   position ? position->duration : (t ? t->audio.duration : std::chrono::milliseconds{0}),
                   slider_to_gain(transport_->volume_percent()), snap.shuffle, snap.repeat,
                   mpris_art_url(t ? t->art : ArtId{}));
  }
#endif
}

#ifdef BH_HAS_MPRIS
// Media controls (and KDE Connect, which forwards them to a phone) want the cover as a file, so
// write each cover once as a small JPEG in the cache folder and hand out its file:// URL.
QString MainWindow::mpris_art_url(ArtId art) {
  if (!art) return {};
  if (art == mpris_art_id_) return mpris_art_url_;
  mpris_art_id_ = art;
  mpris_art_url_.clear();
  const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/mpris-covers";
  const QString file = QDir(dir).filePath(QString::number(static_cast<qlonglong>(art.value)) + ".jpg");
  if (!QFileInfo::exists(file)) {
    const QPixmap pm = covers_.get(art, 512);
    if (pm.isNull() || !QDir().mkpath(dir)) return {};
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly) || !pm.save(&out, "JPG", 90) || !out.commit()) return {};
  }
  mpris_art_url_ = QUrl::fromLocalFile(file).toString();
  return mpris_art_url_;
}
#endif

void MainWindow::on_tick() {
  auto pos = app_.engine.position();
  if (!pos) return;
  transport_->set_position(pos->position, pos->duration);
  now_playing_stage_->set_position(pos->position, app_.engine.state());
#ifdef BH_HAS_MPRIS
  if (mpris_) {
    const auto snap = app_.controller.snapshot();
    const Track* playing = cache_.get(pos->item.id);
    mpris_->update(playing, app_.engine.state(), pos->position, pos->duration,
                   slider_to_gain(transport_->volume_percent()), snap.shuffle, snap.repeat,
                   mpris_art_url(playing ? playing->art : ArtId{}));
  }
#endif

  // Count a play once half the track (or four minutes) has been heard.
  if (pos->item.tag != counted_tag_ && pos->duration.count() > 0 &&
      pos->position >= std::min<std::chrono::milliseconds>(pos->duration / 2, 240s)) {
    counted_tag_ = pos->item.tag;
    (void)db::TrackRepo(app_.db).record_play(pos->item.id, now_ts());  // best effort
    cache_.invalidate(pos->item.id);
    model_.refresh_track(pos->item.id);
  }
  // Scrobble at the point chosen in the Last.fm window.
  if (pos->item.tag != scrobbled_tag_)
    if (const auto at = lastfm_.scrobble_point(pos->duration); at && pos->position >= *at) {
      scrobbled_tag_ = pos->item.tag;
      if (const Track* track = cache_.get(pos->item.id)) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(pos->position).count();
        const auto timestamp = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count() - elapsed;
        lastfm_.scrobble(*track, timestamp);
      }
    }
}

// ------------------------------------------------------------------- library

void MainWindow::add_folder_dialog() {
  LibraryDialog dlg(app_.db, this);
  dlg.exec();
  if (dlg.changed()) {
    artists_stale_ = true;
    reload_all();
    library_.scan_all();
  }
}

void MainWindow::on_scan_finished(int added, int updated, int missing, int errors, bool cancelled) {
  progress_->hide();
  artists_stale_ = true;
  reload_all();
  if (cancelled) {
    statusBar()->showMessage(tr("Scan cancelled"), 5000);
  } else {
    QString msg = tr("Scan complete: %1 new, %2 updated").arg(added).arg(updated);
    if (missing) msg += tr(", %1 missing").arg(missing);
    if (errors) msg += tr(", %1 unreadable").arg(errors);
    statusBar()->showMessage(msg, 8000);
  }
}

}  // namespace bh::ui
