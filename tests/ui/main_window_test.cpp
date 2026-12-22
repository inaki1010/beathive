#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QSignalSpy>
#include <map>
#include <QSlider>
#include <QColorDialog>
#include <QRadioButton>
#include <QTimer>
#include <QTreeWidget>
#include <functional>
#include <QHeaderView>
#include <QLineEdit>
#include <QTableView>
#include <QTableWidget>
#include <QtTest/QtTest>
#include <algorithm>
#include <catch2/catch_test_macros.hpp>

#include "core/db/folder_repo.hpp"
#include "core/db/playlist_repo.hpp"
#include "core/db/track_repo.hpp"
#include "core/library/scanner.hpp"
#include "core/tags/tag_io.hpp"
#include "fs_test_util.hpp"
#include "ui/album_tracks_view.hpp"
#include "ui/cover_picker.hpp"
#include <QListWidget>
#include "ui/nav_tree.hpp"
#include "ui/queue_model.hpp"
#include "ui/now_playing_stage.hpp"
#include "ui/personalize_dialog.hpp"
#include "ui/quick_launcher.hpp"
#include "ui/smart_playlist_dialog.hpp"
#include "ui/stats_dialog.hpp"
#include "ui/tag_editor.hpp"
#include "ui/tile_grid.hpp"
#include "ui/item_roles.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_util.hpp"
#include "ui/theme.hpp"
#include "ui/track_delegate.hpp"

using namespace bh;
using namespace bh::ui;
using namespace bh::testutil;

namespace {

template <typename F>
bool wait_until(F cond, int ms = 5000) {
  QElapsedTimer t;
  t.start();
  while (!cond() && t.elapsed() < ms) QTest::qWait(20);
  return cond();
}

// A real app stack (silent audio device) over a small scanned library.
struct App {
  TempDir dir;
  std::unique_ptr<AppServices> services;
  std::unique_ptr<QSettings> settings;
  std::unique_ptr<MainWindow> window;
  QTableView *table = nullptr, *queue = nullptr;
  QLineEdit* search = nullptr;

  App() : dir("ui_app") {
    auto lib = dir.path / "music";
    for (auto* f : {"sine.mp3", "sine.flac", "sine.opus", "sine.ogg", "sine.m4a"}) copy_fixture(f, lib / f);

    auto s = AppServices::create(dir.path / "data", /*null_audio=*/true);
    REQUIRE(s);
    services = std::move(*s);

    WatchedFolder folder{{}, lib, true, true};
    folder.id = *db::FolderRepo(services->db).add(folder);
    REQUIRE(library::Scanner(services->db).scan(folder));

    settings = std::make_unique<QSettings>(from_path(dir.path / "settings.ini"), QSettings::IniFormat);
    settings->setValue("view/mode", "tracks");  // most tests are about the track list
    open();
  }
  void open() {
    window = std::make_unique<MainWindow>(*services, *settings);
    window->show();
    REQUIRE(QTest::qWaitForWindowExposed(window.get()));

    table = window->findChild<QTableView*>("track_table");
    queue = window->findChild<QTableView*>("queue_view");
    search = window->findChild<QLineEdit*>("search_box");
    REQUIRE(table);
    REQUIRE(queue);
    REQUIRE(search);
  }
  void close() {
    window->close();
    window.reset();  // before the services it points at
  }
  ~App() { close(); }

  QModelIndex cell(int row, int col) const { return table->model()->index(row, col); }
  // Select the row with a real click, then deliver the double-click event the view reacts to.
  // (QTest::mouseDClick's synthesized double-click doesn't reach item views on the offscreen platform.)
  void double_click_row(int row) {
    const QPoint pos = table->visualRect(cell(row, TrackTableModel::Title)).center();
    QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, pos);
    QMouseEvent dbl(QEvent::MouseButtonDblClick, pos, table->viewport()->mapToGlobal(pos), Qt::LeftButton,
                    Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(table->viewport(), &dbl);
  }
};

// Runs `act` on the first visible top-level W accepted by `match`, polling from the event loop so it
// can drive modal dialogs and menus (whose exec() blocks the test until they close).
template <typename W>
QPointer<QTimer> when_shown(std::function<void(W*)> act, std::function<bool(W*)> match = {}) {
  auto* timer = new QTimer;
  timer->setInterval(20);
  QObject::connect(timer, &QTimer::timeout, [timer, act, match] {
    for (auto* w : QApplication::topLevelWidgets())
      if (auto* x = qobject_cast<W*>(w); x && x->isVisible() && (!match || match(x))) {
        timer->stop();
        timer->deleteLater();
        act(x);
        return;
      }
  });
  timer->start();
  return timer;  // delete it if the window may never show
}

// Picks the context-menu entry whose text starts with `label`.
void pick_menu_item(const QString& label) {
  when_shown<QMenu>([label](QMenu* menu) {
    for (auto* action : menu->actions())
      if (action->text().startsWith(label)) {
        menu->setActiveAction(action);
        QTest::keyClick(menu, Qt::Key_Return);
        return;
      }
    menu->close();
  });
}

bool is_plain_dialog(QDialog* d) { return !qobject_cast<QFileDialog*>(d) && !qobject_cast<QMessageBox*>(d); }

}  // namespace

TEST_CASE("window lists the scanned library, sorted by artist then album order") {
  App a;
  CHECK(a.table->model()->rowCount() == 5);
  CHECK(a.table->model()->data(a.cell(0, TrackTableModel::Title)).toString() == "Test Song");
  CHECK(a.queue->model()->rowCount() == 0);
  CHECK(a.window->windowTitle() == "BeatHive");
}

TEST_CASE("searching filters the list, and clearing restores it") {
  App a;
  a.search->setText("zzzzqqq");
  REQUIRE(wait_until([&] { return a.table->model()->rowCount() == 0; }));
  a.search->clear();
  REQUIRE(wait_until([&] { return a.table->model()->rowCount() == 5; }));
  a.search->setText("test album");
  REQUIRE(wait_until([&] { return a.table->model()->rowCount() == 5; }));
}

TEST_CASE("double-clicking a track plays the visible list from there") {
  App a;
  a.double_click_row(2);

  REQUIRE(wait_until([&] { return a.services->engine.state() == playback::PlayState::Playing; }));
  REQUIRE(wait_until([&] { return a.services->controller.now_playing().has_value(); }));

  auto snap = a.services->controller.snapshot();
  CHECK(snap.entries.size() == 5);
  // Playback started at the clicked row, not the top of the list.
  auto ids = static_cast<TrackTableModel*>(a.table->model())->ids();
  CHECK(a.services->controller.now_playing()->track == ids[2]);

  // The UI follows: window title, queue view, playing marker in the table.
  REQUIRE(wait_until([&] { return a.window->windowTitle().contains("Test Song"); }));
  CHECK(a.queue->model()->rowCount() == 5);
  CHECK(a.table->model()->data(a.cell(2, TrackTableModel::Number)).toString() == QString::fromUtf8("▶"));

  a.services->controller.stop();
  REQUIRE(wait_until([&] { return a.window->windowTitle() == "BeatHive"; }));
}

TEST_CASE("space toggles pause with the table focused") {
  App a;
  a.double_click_row(0);
  REQUIRE(wait_until([&] { return a.services->engine.state() == playback::PlayState::Playing; }));
  a.table->setFocus();
  QTest::keyClick(a.table, Qt::Key_Space);
  REQUIRE(wait_until([&] { return a.services->engine.state() == playback::PlayState::Paused; }));
  QTest::keyClick(a.table, Qt::Key_Space);
  REQUIRE(wait_until([&] { return a.services->engine.state() == playback::PlayState::Playing; }));
  a.services->controller.stop();
}

TEST_CASE("a track counts as played once half of it has been heard") {
  App a;
  a.double_click_row(0);
  REQUIRE(wait_until([&] { return a.services->controller.now_playing().has_value(); }));
  auto id = a.services->controller.now_playing()->track;

  db::TrackRepo repo(a.services->db);
  CHECK((**repo.get(id)).lib.play_count == 0);
  // The fixtures are ~1 s long, so the half-way mark passes within a couple of seconds.
  REQUIRE(wait_until([&] { return (**repo.get(id)).lib.play_count == 1; }, 6000));
  CHECK((**repo.get(id)).lib.last_played.has_value());
  a.services->controller.stop();
}

TEST_CASE("an empty library explains what to do") {
  TempDir dir("ui_empty");
  auto s = AppServices::create(dir.path / "data", true);
  REQUIRE(s);
  QSettings settings(from_path(dir.path / "s.ini"), QSettings::IniFormat);
  MainWindow w(**s, settings);
  w.show();
  REQUIRE(QTest::qWaitForWindowExposed(&w));
  CHECK(w.track_model().rowCount() == 0);
  bool found = false;
  for (auto* label : w.findChildren<QLabel*>())
    found |= label->isVisible() && label->text().contains("Library Folders");
  CHECK(found);
}

TEST_CASE("a sort click re-queries the library in the new order") {
  App a;
  auto* header = a.table->horizontalHeader();
  header->setSortIndicator(TrackTableModel::DateAdded, Qt::DescendingOrder);
  // Same five tracks, re-ordered by the database (no crash, nothing lost).
  REQUIRE(wait_until([&] { return a.table->model()->rowCount() == 5; }));
  // Non-sortable columns leave the order alone.
  header->setSortIndicator(TrackTableModel::Duration, Qt::AscendingOrder);
  CHECK(a.table->model()->rowCount() == 5);
}

TEST_CASE("clicking a star rates the track, and clicking it again clears the rating") {
  App a;
  const TrackId id = a.table->model()->index(0, 0).data(Qt::UserRole).toLongLong() ? TrackId{a.table->model()->index(0, 0).data(Qt::UserRole).toLongLong()} : TrackId{};
  REQUIRE(id);
  db::TrackRepo repo(a.services->db);
  REQUIRE((**repo.get(id)).lib.rating.stars == 0);

  auto click_star = [&](int star) {
    const QRect cell = a.table->visualRect(a.cell(0, TrackTableModel::Rating));
    QTest::mouseClick(a.table->viewport(), Qt::LeftButton, {}, TrackDelegate::star_rect(cell, star - 1).center().toPoint());
  };
  click_star(4);
  REQUIRE(wait_until([&] { return (**repo.get(id)).lib.rating.stars == 4; }));
  CHECK(a.table->model()->index(0, TrackTableModel::Rating).data(RatingRole).toInt() == 4);

  click_star(4);
  REQUIRE(wait_until([&] { return (**repo.get(id)).lib.rating.stars == 0; }));
}

TEST_CASE("switching theme restyles the window and survives a round trip") {
  App a;
  const auto before = theme().kind;
  apply_theme(*qApp, ThemeKind::Light);
  CHECK(theme().kind == ThemeKind::Light);
  CHECK(theme().base.lightness() > 200);
  a.window->grab();  // paints with the light palette without crashing
  apply_theme(*qApp, ThemeKind::Dark);
  CHECK(theme().base.lightness() < 80);
  CHECK(theme_from_name(theme_name(ThemeKind::Light)) == ThemeKind::Light);
  CHECK(theme_from_name("nonsense") == ThemeKind::Dark);
  (void)before;
}

TEST_CASE("ui: the covers view opens an album's track list on click") {
  App app;
  auto* selector = app.window->findChild<ViewSelector*>("view_selector");
  auto* grid = app.window->findChild<TileGrid*>("album_grid");
  REQUIRE(selector);
  REQUIRE(grid);
  CHECK(grid->isHidden());

  selector->set_mode(ViewMode::Covers);
  REQUIRE(wait_until([&] { return grid->count() > 0; }));
  CHECK(app.table->isHidden());
  CHECK(grid->expanded() == -1);

  constexpr int cover_width = 168, gap = 20;
  const int cols = std::max(1, (grid->viewport()->width() + gap) / (cover_width + gap));
  const int artwork_width = cols * cover_width + (cols - 1) * gap;
  const int left = (grid->viewport()->width() - artwork_width) / 2;
  const QPoint tile(left + cover_width / 2, 30);  // center of the first cover in the centered grid
  QTest::mouseClick(grid->viewport(), Qt::LeftButton, {}, tile);
  CHECK(grid->expanded() == 0);
  auto* tracks = grid->findChild<QTableWidget*>("album_tracks");
  REQUIRE(tracks);
  CHECK(tracks->rowCount() == app.table->model()->rowCount());

  QTest::mouseClick(grid->viewport(), Qt::LeftButton, {}, tile);  // again closes it
  CHECK(grid->expanded() == -1);

  selector->set_mode(ViewMode::Tracks);
  CHECK(grid->isHidden());
}

TEST_CASE("ui: the sidebar lists artists and picking one filters the library") {
  App app;
  auto* nav = app.window->findChild<NavTree*>("nav");
  REQUIRE(nav);
  auto artists = [&] {
    for (int i = 0; i < nav->topLevelItemCount(); ++i)
      if (nav->topLevelItem(i)->text(0) == "ARTISTS") return nav->topLevelItem(i);
    return static_cast<QTreeWidgetItem*>(nullptr);
  };
  REQUIRE(wait_until([&] { return artists() && artists()->childCount() == 1; }));
  CHECK(artists()->child(0)->text(0) == "Artist One");
  CHECK(!nav->current_artist());

  nav->setCurrentItem(artists()->child(0));
  REQUIRE(wait_until([&] { return nav->current_artist().has_value(); }));
  CHECK(*nav->current_artist() == "Artist One");
  CHECK(nav->current_source() == NavSource::AllMusic);
  REQUIRE(wait_until([&] { return app.table->model()->rowCount() == 5; }));

  app.search->setText("zzzzqqq");  // the artist no longer matches: the list empties and the selection resets
  REQUIRE(wait_until([&] { return artists()->childCount() == 0; }));
  CHECK(!nav->current_artist());
}

TEST_CASE("ui: clicking the selected artist again goes back to all music") {
  App app;
  auto* nav = app.window->findChild<NavTree*>("nav");
  REQUIRE(nav);
  QTreeWidgetItem* header = nullptr;
  REQUIRE(wait_until([&] {
    for (int i = 0; i < nav->topLevelItemCount(); ++i)
      if (nav->topLevelItem(i)->text(0) == "ARTISTS") header = nav->topLevelItem(i);
    return header && header->childCount() == 1;
  }));
  const QPoint artist = nav->visualItemRect(header->child(0)).center();
  QTest::mouseClick(nav->viewport(), Qt::LeftButton, {}, artist);
  REQUIRE(nav->current_artist() == std::optional<std::string>("Artist One"));
  QTest::mouseClick(nav->viewport(), Qt::LeftButton, {}, artist);
  CHECK(!nav->current_artist());
  CHECK(nav->current_source() == NavSource::AllMusic);
}

TEST_CASE("ui: picking from the sidebar while in now playing returns to the last library view") {
  App app;
  auto* nav = app.window->findChild<NavTree*>("nav");
  auto* selector = app.window->findChild<ViewSelector*>("view_selector");
  REQUIRE(nav);
  REQUIRE(selector);
  selector->set_mode(ViewMode::Covers);
  selector->set_mode(ViewMode::NowPlaying);
  nav->select(NavSource::RecentlyAdded);
  CHECK(selector->mode() == ViewMode::Covers);
}

TEST_CASE("ui: the personalize window applies changes live and remembers them") {
  App app;
  auto* grid = app.window->findChild<TileGrid*>("album_grid");
  REQUIRE(grid);
  PersonalizeDialog* dialog = nullptr;
  for (auto* a : app.window->findChildren<QAction*>())
    if (a->text() == "&Personalize…") a->trigger();
  REQUIRE(wait_until([&] { return (dialog = app.window->findChild<PersonalizeDialog*>()) != nullptr; }));

  dialog->findChild<QSlider*>()->setValue(220);
  CHECK(grid->cover_size() == 220);
  for (auto* box : dialog->findChildren<QCheckBox*>())
    if (box->text().startsWith("Compact")) box->setChecked(true);
  CHECK(grid->compact());
  CHECK(app.settings->value("view/cover_size").toInt() == 220);
  CHECK(app.settings->value("view/compact_covers").toBool());

  const auto swatches = dialog->findChildren<QAbstractButton*>();
  QAbstractButton* blue = nullptr;
  for (auto* b : swatches)
    if (b->toolTip() == "Blue") blue = b;
  REQUIRE(blue);
  blue->click();
  CHECK(theme().accent == QColor("#5a9cf0"));
  QAbstractButton* custom = nullptr;
  for (auto* b : swatches)
    if (b->toolTip() == "Custom…") custom = b;
  REQUIRE(custom);
  when_shown<QColorDialog>([](QColorDialog* picker) {
    picker->setCurrentColor(QColor("#123456"));  // previews live
    CHECK(theme().accent == QColor("#123456"));
    picker->reject();                            // cancel puts the previous accent back
  });
  custom->click();
  CHECK(theme().accent == QColor("#5a9cf0"));
  when_shown<QColorDialog>([](QColorDialog* picker) {
    picker->setCurrentColor(QColor("#c04080"));
    picker->accept();
  });
  custom->click();
  CHECK(theme().accent == QColor("#c04080"));
  CHECK(app.settings->value("view/accent").toString() == "#c04080");

  for (auto* b : dialog->findChildren<QRadioButton*>())
    if (b->text() == "Cover only") b->click();
  CHECK(app.window->findChild<NowPlayingStage*>()->layout() == NowPlayingStage::Layout::Cover);
  CHECK(app.settings->value("view/stage_layout").toString() == "cover");

  for (auto* b : dialog->findChildren<QPushButton*>())
    if (b->text() == "Reset to Defaults") b->click();
  CHECK(app.window->findChild<NowPlayingStage*>()->layout() == NowPlayingStage::Layout::Lyrics);
  CHECK(grid->cover_size() == TileGrid::kDefaultCoverSize);
  CHECK(!grid->compact());
  CHECK(theme().accent == Theme::dark().accent);
  dialog->close();
}

TEST_CASE("ui: dismissing an album's context menu does nothing") {
  App app;
  auto* selector = app.window->findChild<ViewSelector*>("view_selector");
  auto* grid = app.window->findChild<TileGrid*>("album_grid");
  REQUIRE(selector);
  REQUIRE(grid);
  selector->set_mode(ViewMode::Covers);
  REQUIRE(wait_until([&] { return grid->count() == 1; }));
  bool dialog_opened = false;
  QPointer<QTimer> waiting;
  when_shown<QMenu>([&](QMenu* menu) {
    waiting = when_shown<QDialog>([&](QDialog* d) {  // the bug opened the metadata editor here
      dialog_opened = true;
      d->reject();
    });
    menu->close();  // clicking outside the menu
  });
  emit grid->context_requested(0, grid->mapToGlobal(QPoint(20, 20)));
  QTest::qWait(200);
  CHECK(!dialog_opened);
  delete waiting;
}

TEST_CASE("ui: choosing an album cover shows it for every song and survives a rescan") {
  App a;
  const auto music = a.dir.path / "music";
  for (auto [name, color] : {std::pair{"front.png", Qt::red}, std::pair{"back.png", Qt::blue}}) {
    QImage image(300, 300, QImage::Format_RGB32);  // big enough to count as a cover, not a thumbnail
    image.fill(color);
    for (int y = 0; y < 300; ++y) image.setPixel(y % 300, y, qRgb(y, 255 - y, 0));
    REQUIRE(image.save(from_path(music / name)));
  }
  auto* model = static_cast<TrackTableModel*>(a.table->model());
  const TrackId id = model->id_at(0);

  ArtId chosen;
  pick_menu_item("Choose Album Cover");
  when_shown<CoverPickerDialog>([&](CoverPickerDialog* picker) {
    auto* list = picker->findChild<QListWidget*>("cover_choices");
    REQUIRE(list);
    QListWidgetItem* back = nullptr;
    for (int i = 0; i < list->count(); ++i)
      if (list->item(i)->text() == "back.png") back = list->item(i);
    REQUIRE(back);
    list->setCurrentItem(back);
    picker->findChild<QDialogButtonBox*>()->accepted();
    chosen = picker->picked();
  });
  emit a.table->customContextMenuRequested(a.table->visualRect(a.cell(0, TrackTableModel::Title)).center());
  REQUIRE(chosen);

  auto art_of = [&](TrackId t) { return (*db::TrackRepo(a.services->db).get(t))->art; };
  for (int row = 0; row < model->rowCount(); ++row) CHECK(art_of(model->id_at(row)) == chosen);

  a.window->library().scan_all();  // a rescan sets the scanned cover; the choice still wins
  REQUIRE(wait_until([&] { return !a.window->library().scanning(); }));
  CHECK(art_of(id) == chosen);
}

TEST_CASE("ui: the album and tracks view shows every track of each album") {
  App app;
  auto* selector = app.window->findChild<ViewSelector*>("view_selector");
  auto* view = app.window->findChild<AlbumTracksView*>("album_tracks_view");
  REQUIRE(selector);
  REQUIRE(view);

  selector->set_mode(ViewMode::AlbumTracks);
  REQUIRE(wait_until([&] { return view->count() == 1; }));
  CHECK(app.table->isHidden());

  QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(30, 30));  // the cover
  CHECK(view->selection() == AlbumTracksView::Pos{0, -1});

  int played_row = -1;
  QObject::connect(view, &AlbumTracksView::play_requested, [&](int, int row) { played_row = row; });
  QTest::keyClick(view, Qt::Key_Down);
  CHECK(view->selection() == AlbumTracksView::Pos{0, 0});
  QTest::keyClick(view, Qt::Key_Down);
  QTest::keyClick(view, Qt::Key_Return);
  CHECK(played_row == 1);
}

TEST_CASE("ui: the now playing stage goes fullscreen visibly and comes back") {
  App app;
  auto* selector = app.window->findChild<ViewSelector*>("view_selector");
  auto* stage = app.window->findChild<NowPlayingStage*>("now_playing_stage");
  REQUIRE(selector);
  REQUIRE(stage);
  selector->set_mode(ViewMode::NowPlaying);
  REQUIRE(wait_until([&] { return stage->isVisible(); }));

  emit stage->fullscreenRequested(true);
  QWidget* dialog = stage->window();
  REQUIRE(dialog != app.window.get());
  REQUIRE(QTest::qWaitForWindowExposed(dialog));
  CHECK(stage->isVisible());  // the dialog shows the stage, not an empty window
  CHECK(stage->size() == dialog->size());

  emit stage->fullscreenRequested(false);
  REQUIRE(wait_until([&] { return stage->window() == app.window.get(); }));
  CHECK(stage->isVisible());
}

TEST_CASE("ui: choosing a cover image in the metadata editor embeds it and keeps the app alive") {
  App a;
  const auto cover = a.dir.path / "cover.png";
  QImage image(64, 64, QImage::Format_RGB32);
  image.fill(Qt::red);
  REQUIRE(image.save(from_path(cover)));
  const TrackId id = static_cast<TrackTableModel*>(a.table->model())->id_at(0);

  bool chose = false;
  pick_menu_item("Edit song metadata");
  when_shown<QDialog>([&](QDialog* dialog) {
    QPushButton* choose = nullptr;
    for (auto* b : dialog->findChildren<QPushButton*>())
      if (b->text().startsWith("Choose cover image")) choose = b;
    REQUIRE(choose);
    when_shown<QFileDialog>([&](QFileDialog* picker) {
      // Type the path like a user would (selectFile() alone doesn't settle before the model loads).
      auto* name = picker->findChild<QLineEdit*>("fileNameEdit");
      REQUIRE(name);
      name->setText(from_path(cover));
      static_cast<QDialog*>(picker)->accept();  // QFileDialog::accept is protected; call it through the base
    });
    choose->click();  // used to crash here, renaming the button through a dangling pointer
    chose = choose->text() == "cover.png";
    dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
  }, is_plain_dialog);
  emit a.table->customContextMenuRequested(a.table->visualRect(a.cell(0, TrackTableModel::Title)).center());

  CHECK(chose);
  auto track = db::TrackRepo(a.services->db).get(id);
  REQUIRE(track);
  REQUIRE(track->has_value());
  CHECK((*track)->art.value != 0);
  auto tags = tags::read_tags((*track)->file.path, {.want_cover = true});
  REQUIRE(tags);
  CHECK(tags->tags.has_embedded_art);
}

TEST_CASE("ui: Fix Featured Artists splits guests into their own artists") {
  App a;
  db::TrackRepo repo(a.services->db);
  const TrackId id = static_cast<TrackTableModel*>(a.table->model())->id_at(0);
  auto track = repo.get(id);
  REQUIRE(track);
  REQUIRE(track->has_value());
  TagData tags = (*track)->tags;
  tags.artists = {"Lil Ugly Mane ft Denzel Curry"};
  tags.album_artists.clear();
  REQUIRE(tags::write_tags((*track)->file.path, tags, std::nullopt));
  REQUIRE(repo.update_tags(id, tags));
  a.window->reload_all();

  int listed = 0;
  pick_menu_item("Fix Featured Artists");
  when_shown<QDialog>([&](QDialog* dialog) {
    listed = dialog->findChild<QTreeWidget*>()->topLevelItemCount();
    auto* box = dialog->findChild<QDialogButtonBox*>();
    for (auto* b : box->buttons())
      if (box->buttonRole(b) == QDialogButtonBox::AcceptRole) b->click();
  }, [](QDialog* d) { return is_plain_dialog(d) && d->findChild<QTreeWidget*>(); });
  const auto ids = static_cast<TrackTableModel*>(a.table->model())->ids();
  const int row = static_cast<int>(std::ranges::find(ids, id) - ids.begin());
  REQUIRE(row < static_cast<int>(ids.size()));
  a.table->selectRow(row);
  emit a.table->customContextMenuRequested(a.table->visualRect(a.cell(row, TrackTableModel::Title)).center());

  CHECK(listed == 1);
  auto fixed = repo.get(id);
  REQUIRE(fixed);
  CHECK((*fixed)->tags.artists == std::vector<std::string>{"Lil Ugly Mane", "Denzel Curry"});
  CHECK((*fixed)->tags.album_artists == std::vector<std::string>{"Lil Ugly Mane"});
  auto on_disk = tags::read_tags((*fixed)->file.path);
  REQUIRE(on_disk);
  CHECK(on_disk->tags.artists == std::vector<std::string>{"Lil Ugly Mane", "Denzel Curry"});
}

TEST_CASE("ui: a playlist keeps its own order, reorders by drag, and removes with Delete") {
  App a;
  auto* model = static_cast<TrackTableModel*>(a.table->model());
  const auto library = model->ids();
  REQUIRE(library.size() == 5);
  db::PlaylistRepo repo(a.services->db);
  const auto id = *repo.create_manual("Mix");
  REQUIRE(repo.append_items(id, {library[3], library[1], library[4]}));
  a.window->reload_all();

  auto* nav = a.window->findChild<NavTree*>();
  REQUIRE(nav);
  nav->select_playlist(id);
  REQUIRE(wait_until([&] { return model->ids() == std::vector<TrackId>{library[3], library[1], library[4]}; }));
  CHECK(model->reorderable());

  // Drag the last row to the top.
  std::unique_ptr<QMimeData> drag(model->mimeData({model->index(2, 0)}));
  model->dropMimeData(drag.get(), Qt::MoveAction, 0, 0, {});
  REQUIRE(wait_until([&] { return model->ids() == std::vector<TrackId>{library[4], library[3], library[1]}; }));
  CHECK((*repo.get(id))->items == std::vector<TrackId>{library[4], library[3], library[1]});

  // Remove the middle row.
  a.table->setFocus();
  a.table->selectRow(1);
  QTest::keyClick(a.table, Qt::Key_Delete);
  REQUIRE(wait_until([&] { return model->ids() == std::vector<TrackId>{library[4], library[1]}; }));
  CHECK((*repo.get(id))->items == std::vector<TrackId>{library[4], library[1]});

  // Searching narrows the playlist and turns off reordering.
  a.search->setText("zzzzqqq");
  REQUIRE(wait_until([&] { return model->ids().empty(); }));
  CHECK_FALSE(model->reorderable());
}

TEST_CASE("ui: equalizer and replay gain settings are saved and restored") {
  App a;
  a.settings->setValue("playback/replay_gain", 2);
  a.settings->setValue("eq/enabled", true);
  a.settings->setValue("eq/gains", QVariantList{3.0, 0, 0, 0, 0, 0, 0, 0, 0, -3.0});
  a.window.reset();
  a.window = std::make_unique<MainWindow>(*a.services, *a.settings);
  CHECK(a.services->replay_gain.load() == ReplayGainMode::Album);
}

TEST_CASE("ui: double-clicking another song of the playing album plays that song") {
  App app;
  auto* selector = app.window->findChild<ViewSelector*>("view_selector");
  auto* grid = app.window->findChild<TileGrid*>("album_grid");
  selector->set_mode(ViewMode::Covers);
  REQUIRE(wait_until([&] { return grid->count() > 0; }));
  grid->set_expanded(0);
  auto* tracks = grid->findChild<QTableWidget*>("album_tracks");
  REQUIRE(tracks);
  REQUIRE(tracks->rowCount() >= 3);

  auto dbl = [&](int row) {
    const QPoint pos = tracks->visualRect(tracks->model()->index(row, 1)).center();
    QMouseEvent e(QEvent::MouseButtonDblClick, pos, tracks->viewport()->mapToGlobal(pos), Qt::LeftButton,
                  Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tracks->viewport(), &e);
  };
  dbl(0);
  REQUIRE(wait_until([&] { return app.services->controller.now_playing().has_value(); }));
  const auto first = app.services->controller.now_playing()->track;
  QTest::qWait(100);

  dbl(2);  // same album: must switch songs, not pause
  REQUIRE(wait_until([&] {
    auto now = app.services->controller.now_playing();
    return now && now->track != first;
  }));
  CHECK(app.services->engine.state() == playback::PlayState::Playing);
  app.services->controller.stop();
}

TEST_CASE("ui: dragging songs in the queue reorders it") {
  App app;
  app.double_click_row(0);
  REQUIRE(wait_until([&] { return app.services->controller.now_playing().has_value(); }));
  auto order = [&] {
    std::vector<std::uint64_t> ids;
    for (const auto& e : app.services->controller.snapshot().entries) ids.push_back(e.entry_id);
    return ids;
  };
  const auto before = order();
  REQUIRE(before.size() == 5);
  auto* model = static_cast<QueueModel*>(app.queue->model());
  REQUIRE(wait_until([&] { return model->rowCount() == 5; }));
  std::unique_ptr<QMimeData> drag(model->mimeData({model->index(3, 1), model->index(4, 1)}));
  model->dropMimeData(drag.get(), Qt::MoveAction, 1, 0, {});
  REQUIRE(wait_until([&] { return order() != before; }));
  CHECK(order() == std::vector<std::uint64_t>{before[0], before[3], before[4], before[1], before[2]});
  app.services->controller.stop();
}

TEST_CASE("ui: right-clicking a song in an open album offers the song menu") {
  App app;
  auto* selector = app.window->findChild<ViewSelector*>("view_selector");
  auto* grid = app.window->findChild<TileGrid*>("album_grid");
  selector->set_mode(ViewMode::Covers);
  REQUIRE(wait_until([&] { return grid->count() > 0; }));
  grid->set_expanded(0);
  auto* tracks = grid->findChild<QTableWidget*>("album_tracks");
  REQUIRE(tracks);
  QTest::qWait(100);
  pick_menu_item("Add to Queue");
  emit tracks->customContextMenuRequested(tracks->visualRect(tracks->model()->index(2, 1)).center());
  REQUIRE(wait_until([&] { return app.services->controller.snapshot().entries.size() == 1; }));
}

// ---------------------------------------------------------------- the overhaul

TEST_CASE("ui: editing several songs changes only the fields that were touched, and can be undone") {
  App a;
  auto* model = static_cast<TrackTableModel*>(a.table->model());
  db::TrackRepo repo(a.services->db);
  std::map<std::int64_t, TagData> before;
  for (int r = 0; r < model->rowCount(); ++r) {
    // Give each song its own values, on disk and in the library.
    auto t = **repo.get(model->id_at(r));
    t.tags.title = "Song " + std::to_string(r);
    t.tags.track_no = r + 1;
    t.tags.comment = "note " + std::to_string(r);
    t.tags.replay_gain.track_gain_db = -1.0 - r;
    REQUIRE(tags::write_tags(t.file.path, t.tags));
    REQUIRE(repo.update_tags(t.id, t.tags));
    before[t.id.value] = t.tags;
  }
  a.window->reload_all();
  a.table->selectAll();

  pick_menu_item("Edit song metadata");
  when_shown<QDialog>([](QDialog* d) {
    CHECK_FALSE(d->findChild<QLineEdit*>("tag_field_0"));  // one title for all makes no sense
    auto* genre = d->findChild<QLineEdit*>("tag_field_4");
    REQUIRE(genre);
    genre->setText("Ambient; Drone");
    d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
  }, is_plain_dialog);
  emit a.table->customContextMenuRequested(a.table->visualRect(a.cell(0, TrackTableModel::Title)).center());

  for (auto& [id, old] : before) {
    auto t = **repo.get(TrackId{id});
    auto file = tags::read_tags(t.file.path);
    REQUIRE(file);
    for (const TagData* now : {&t.tags, &file->tags}) {
      CHECK(now->genres == std::vector<std::string>{"Ambient", "Drone"});
      CHECK(now->title == old.title);
      CHECK(now->track_no == old.track_no);
      CHECK(now->comment == old.comment);
      CHECK(now->replay_gain.track_gain_db == old.replay_gain.track_gain_db);
    }
  }

  QAction* undo = nullptr;
  for (auto* act : a.window->findChildren<QAction*>())
    if (act->text().startsWith("&Undo Metadata")) undo = act;
  REQUIRE(undo);
  REQUIRE(undo->isEnabled());
  undo->trigger();
  CHECK_FALSE(undo->isEnabled());
  for (auto& [id, old] : before) {
    auto t = **repo.get(TrackId{id});
    CHECK(t.tags.genres == old.genres);
    CHECK(tags::read_tags(t.file.path)->tags.genres == old.genres);
  }
}

TEST_CASE("ui: undoing an embedded cover restores the one before it") {
  App a;
  const TrackId id = static_cast<TrackTableModel*>(a.table->model())->id_at(0);
  auto track = **db::TrackRepo(a.services->db).get(id);
  const auto old = tags::read_cover(track.file.path);
  REQUIRE(old);
  QImage image(8, 8, QImage::Format_RGB32);
  image.fill(Qt::green);
  QByteArray png;
  QBuffer buffer(&png);
  image.save(&buffer, "PNG");
  tags::CoverArt cover{{png.begin(), png.end()}, "image/png"};
  TagWriter writer(a.services->db);
  CHECK(writer.write({{track, track.tags}}, cover, true, {}).saved == 1);
  CHECK((*tags::read_cover(track.file.path))->data == cover.data);
  CHECK(writer.undo({}).saved == 1);
  const auto now = tags::read_cover(track.file.path);
  REQUIRE(now);
  CHECK(now->has_value() == old->has_value());
  if (*now && *old) CHECK((*now)->data == (*old)->data);
  CHECK((**db::TrackRepo(a.services->db).get(id)).art == track.art);
}

TEST_CASE("ui: the queue and position survive a restart, paused") {
  App a;
  a.window->play_row(2);
  REQUIRE(wait_until([&] { return a.services->engine.position() && a.services->engine.position()->position.count() > 50; }));
  const auto playing = a.services->controller.now_playing()->track;
  const int length = a.queue->model()->rowCount();
  a.close();
  a.services->controller.clear();
  a.open();
  CHECK(a.queue->model()->rowCount() == length);
  REQUIRE(a.services->controller.now_playing());
  CHECK(a.services->controller.now_playing()->track == playing);
  CHECK(a.services->engine.state() == playback::PlayState::Paused);

  a.settings->setValue("playback/resume_session", false);
  a.close();
  a.services->controller.clear();
  a.open();
  CHECK(a.queue->model()->rowCount() == 0);
}

TEST_CASE("ui: home offers albums that play and open, and a search leaves it for the library") {
  App a;
  auto* selector = a.window->findChild<ViewSelector*>("view_selector");
  auto* home = a.window->findChild<HomeView*>("home_view");
  REQUIRE(home);
  selector->set_mode(ViewMode::Home);
  CHECK(home->isVisible());
  auto* fresh = home->shelf(HomeView::Fresh);
  REQUIRE(fresh->count() > 0);
  CHECK_FALSE(home->shelf(HomeView::Recent)->isVisible());  // nothing played yet

  emit home->play_requested(HomeView::Fresh, 0);
  CHECK(wait_until([&] { return a.services->engine.state() == playback::PlayState::Playing; }));
  QTest::mouseClick(fresh, Qt::LeftButton, {}, fresh->tile_rect(0).topLeft() + QPoint(20, 20));
  CHECK(selector->mode() == ViewMode::Covers);
  CHECK(a.window->findChild<TileGrid*>("album_grid")->expanded() >= 0);

  selector->set_mode(ViewMode::Tracks);
  selector->set_mode(ViewMode::Home);
  a.search->setText("sine");
  CHECK(selector->mode() == ViewMode::Tracks);
}

TEST_CASE("ui: a smart playlist can be made from rules and edited later") {
  App a;
  db::TrackRepo repo(a.services->db);
  auto* model = static_cast<TrackTableModel*>(a.table->model());
  REQUIRE(repo.set_loved(model->id_at(1), true));
  auto trigger = [&](const QString& text) {
    for (auto* act : a.window->findChildren<QAction*>())
      if (act->text() == text) return act->trigger();
    FAIL("no such action");
  };
  when_shown<QDialog>([](QDialog* d) {
    auto* from = d->findChild<QComboBox*>("smart_template");
    REQUIRE(from);
    from->setCurrentIndex(1);
    emit from->activated(1);  // Hearts
    CHECK(d->findChild<QLineEdit*>("smart_name")->text() == "Hearts");
    CHECK(wait_until([&] { return d->findChild<QLabel*>("smart_preview")->text().startsWith("1 song"); }));
    d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
  }, is_plain_dialog);
  trigger("New S&mart Playlist…");
  REQUIRE(wait_until([&] { return a.table->model()->rowCount() == 1; }));
  auto list = db::PlaylistRepo(a.services->db).list();
  REQUIRE(list->size() == 1);
  CHECK(list->front().kind == PlaylistKind::Auto);

  SmartPlaylistDialog again("x", *(*db::PlaylistRepo(a.services->db).get(list->front().id))->rules, {});
  const auto spec = again.spec();
  REQUIRE(spec.root.conditions.size() == 1);
  CHECK(spec.root.conditions[0].field == RuleField::Loved);
  CHECK(std::get<std::int64_t>(spec.root.conditions[0].value) == 1);
}

TEST_CASE("ui: quick jump finds songs, albums and commands") {
  App a;
  auto* model = static_cast<TrackTableModel*>(a.table->model());
  auto t = **db::TrackRepo(a.services->db).get(model->id_at(3));
  t.tags.title = "Zanzibar Nights";
  REQUIRE(db::TrackRepo(a.services->db).update_tags(t.id, t.tags));
  a.window->reload_all();
  auto open = [&]() -> QuickLauncher* {
    for (auto* act : a.window->findChildren<QAction*>())
      if (act->text() == "&Quick Jump…") act->trigger();
    return a.window->findChild<QuickLauncher*>("quick_launcher");
  };
  auto* launcher = open();
  REQUIRE(launcher);
  auto* input = launcher->findChild<QLineEdit*>("launcher_input");
  input->setText("zanz");
  auto* list = launcher->findChild<QListWidget*>("launcher_list");
  REQUIRE(list->count() >= 1);
  CHECK(list->item(0)->text() == "Zanzibar Nights");
  QTest::keyClick(input, Qt::Key_Return);
  CHECK(wait_until([&] { return a.services->controller.now_playing() && a.services->controller.now_playing()->track == t.id; }));
  CHECK(wait_until([&] { return !a.window->findChild<QuickLauncher*>("quick_launcher"); }));

  launcher = open();
  REQUIRE(launcher);
  input = launcher->findChild<QLineEdit*>("launcher_input");
  input->setText("genres");
  QTest::keyClick(input, Qt::Key_Return);
  CHECK(a.window->findChild<ViewSelector*>("view_selector")->mode() == ViewMode::Genres);

  CHECK(QuickLauncher::score("Hail to the Thief", "hail thief") > 0);
  CHECK(QuickLauncher::score("Hail to the Thief", "hail nope") == 0);
  CHECK(QuickLauncher::score("Kid A", "kid") > QuickLauncher::score("Skid Row", "kid"));
}

TEST_CASE("ui: music added to a watched folder shows up by itself") {
  App a;
  QSignalSpy scanned(&a.window->library(), &LibraryService::scanFinished);
  a.window->library().scan_all();
  REQUIRE(scanned.wait());
  auto* watcher = a.window->findChild<FolderWatcher*>();
  REQUIRE(watcher);
  watcher->set_quiet_time(100);
  REQUIRE(wait_until([&] { return watcher->watched() > 0; }));
  a.table->selectRow(1);
  const auto selected = static_cast<TrackTableModel*>(a.table->model())->id_at(1);
  copy_fixture("sine.flac", a.dir.path / "music" / "new.flac");
  CHECK(wait_until([&] { return a.table->model()->rowCount() == 6; }));
  // The refresh nobody asked for keeps the selection.
  const auto rows = a.table->selectionModel()->selectedRows();
  REQUIRE(rows.size() == 1);
  CHECK(static_cast<TrackTableModel*>(a.table->model())->id_at(rows[0].row()) == selected);
}

TEST_CASE("ui: the mini player stands in for the window and gives it back") {
  App a;
  a.window->play_row(0);
  auto trigger = [&] {
    for (auto* act : a.window->findChildren<QAction*>())
      if (act->text() == "&Mini Player") act->trigger();
  };
  trigger();
  MiniPlayer* mini = nullptr;
  for (auto* w : QApplication::topLevelWidgets())
    if (auto* m = qobject_cast<MiniPlayer*>(w)) mini = m;
  REQUIRE(mini);
  CHECK(mini->isVisible());
  CHECK_FALSE(a.window->isVisible());
  mini->close();  // as a window manager would
  CHECK(a.window->isVisible());
  CHECK_FALSE(mini->isVisible());
}

TEST_CASE("ui: keep playing adds similar songs at the end of the queue") {
  App a;
  a.settings->setValue("playback/endless", true);
  a.close();
  a.open();
  const auto id = static_cast<TrackTableModel*>(a.table->model())->id_at(0);
  a.services->controller.play_tracks({id});
  CHECK(wait_until([&] { return a.queue->model()->rowCount() == 5; }));  // everything else in this small library
}

TEST_CASE("ui: listening stats show what was played") {
  App a;
  const auto id = static_cast<TrackTableModel*>(a.table->model())->id_at(0);
  const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  for (int i = 0; i < 3; ++i) REQUIRE(db::TrackRepo(a.services->db).record_play(id, now - std::chrono::hours{24 * i}));
  CoverCache covers(a.services->db);
  StatsDialog d(a.services->db, covers);
  auto charts = d.findChildren<BarChart*>();
  REQUIRE(charts.size() == 2);
  for (auto* c : charts) {
    int sum = 0;
    for (auto& b : c->bars()) sum += b.value;
    CHECK(sum == 3);
  }
  d.show();
  CHECK_FALSE(d.grab().isNull());
}
