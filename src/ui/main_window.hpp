#pragma once
#include <map>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableView>
#include <QTimer>
#include <memory>
#include <unordered_set>

#include "ui/app_services.hpp"
#include "ui/cover_cache.hpp"
#include "ui/album_tracks_view.hpp"
#include "ui/controls.hpp"
#include "ui/equalizer_dialog.hpp"
#include "ui/folder_watcher.hpp"
#include "ui/home_view.hpp"
#include "ui/mini_player.hpp"
#include "ui/quick_launcher.hpp"
#include "ui/tag_editor.hpp"
#include "ui/genres_view.hpp"
#include "ui/glyphs.hpp"
#include "ui/library_service.hpp"
#include "ui/library_sort.hpp"
#include "ui/lastfm_scrobbler.hpp"
#ifdef BH_HAS_MPRIS
#include "ui/mpris_bridge.hpp"
#endif
#include "ui/lyrics_service.hpp"
#include "ui/online_cover_service.hpp"
#include "ui/nav_tree.hpp"
#include "ui/now_playing_panel.hpp"
#include "ui/now_playing_stage.hpp"
#include "ui/personalize_dialog.hpp"
#include "ui/playlists_view.hpp"
#include "ui/playback_bridge.hpp"
#include "ui/queue_model.hpp"
#include "ui/tile_grid.hpp"
#include "ui/track_table_model.hpp"
#include "ui/transport_bar.hpp"
#include "ui/updater.hpp"
#include "ui/view_selector.hpp"

class QDialog;
class QMenu;

namespace bh::ui {

class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  MainWindow(AppServices& app, QSettings& settings, QWidget* parent = nullptr);
  ~MainWindow() override;

  LibraryService& library() { return library_; }
  TrackTableModel& track_model() { return model_; }
  void reload_all();  // rebuild browse lists and the track list from the database
  void play_row(int row);  // replace the queue with the visible list and start at `row`

 protected:
  void closeEvent(QCloseEvent*) override;
  bool eventFilter(QObject*, QEvent*) override;

 private:
  void build_ui();
  void build_menus();
  void restore_settings();
  void save_settings();

  db::TrackFilter base_filter() const;
  db::TrackSort current_sort() const;
  void reload_tracks();
  void reload_albums();
  void reload_genres();  // the Genres view: its genre tiles, or the open genre's header
  std::vector<TrackId> genre_track_ids(const std::string& genre);
  void play_genre(const std::string& genre, bool shuffle);
  void show_genre_menu(const std::string& genre, const QPoint& global);
  void set_view_mode(ViewMode mode);
  void set_stage_fullscreen(bool fullscreen);
  std::vector<TrackId> album_track_ids(const AlbumSummary& album);
  DetailData detail_for(const std::vector<TrackId>& ids, const QString& title, const QString& lead);
  void play_ids(const std::vector<TrackId>& ids, int start_row);
  // Play / Play Next / Add to Queue for an album's tracks. `row` >= 0 narrows the queue actions to
  // that one track (and Play starts the album from it).
  // With `album` off the songs are an arbitrary mix, so nothing that acts on their album is offered.
  void show_tile_menu(const std::vector<TrackId>& ids, int row, const QPoint& global, const QString& play_label, bool album = true);
  db::TrackFilter current_filter() const;
  void update_empty_hint();
  void sync_playback();
  void on_tick();

  std::vector<TrackId> selected_ids() const;
  std::vector<int> selected_rows() const;
  void show_track_menu(const QPoint& pos);
  // Adds "Find Lyrics Online" and "Remove Lyric File" for `ids`; returns those two actions.
  std::pair<QAction*, QAction*> add_lyrics_actions(QMenu& menu, const std::vector<TrackId>& ids);
  void handle_lyrics_action(QAction* picked, const std::pair<QAction*, QAction*>& actions, const std::vector<TrackId>& ids);
  void edit_metadata(const std::vector<TrackId>& ids, bool album);
  // Writes the changes (see TagWriter), refreshes everything and reports. Returns songs saved.
  int save_tags(const std::vector<TagWriter::Change>& changes, const std::optional<tags::CoverArt>& cover, bool whole_album);
  void undo_tags();
  void tags_changed(const TagWriter::Outcome& result, const QString& done);
  void remove_missing();

  // --- main_window_extras.cpp ---
  // Home.
  void reload_home();  // only if something changed since it was last built
  void home_action(int row, int index, bool play);
  void shuffle_all();
  std::vector<TrackId> whole_album_ids(const AlbumKey& key);  // whatever the search or sidebar shows
  void show_album(const AlbumKey& key);
  void show_artist(const std::string& name);
  void stats_dialog();
  void quick_launcher();
  std::vector<QuickLauncher::Entry> launcher_entries(const QString& typed, const std::vector<AlbumSummary>& albums,
                                                     const std::vector<ArtistSummary>& artists,
                                                     const std::map<std::string, ArtId>& artist_art);
  // Smart playlists.
  void new_smart_playlist();
  void edit_smart_playlist(PlaylistId id);
  QString describe_matches(const AutoPlaylistSpec& spec);
  // Playback options.
  void build_playback_options(QMenu* menu);
  void fill_output_menu(QMenu* menu);
  void set_sleep(int minutes);  // 0 = off
  void sleep_tick();
  void start_radio(TrackId seed);
  void keep_playing(const playback::QueueSnapshot& snap);  // tops up the queue on its last song
  void seek_by(std::chrono::milliseconds delta);
  void save_session();
  void restore_session();
  // Mini player.
  void enter_mini();
  void leave_mini();
  void sync_mini(const Track* t);
  // Sidebar pictures arrive in the background.
  void pump_artist_icons();
  // After a scan nobody asked for: refresh without losing the user's place.
  void reload_in_place();
  // Picks the cover shown for one song, or for its whole album.
  void choose_cover(TrackId track, bool whole_album);
  // Looks the album's cover up online, then either writes it into the songs or adds it to the
  // album's cover choices, as the user decides.
  void find_cover_online(TrackId track);
  std::vector<Track> album_tracks(const Track& t);
  // Previews and applies fix_featured_artists() to `ids` (empty = the whole library).
  void fix_featured_artists_dialog(std::vector<TrackId> ids);
  void lastfm_settings_dialog();
  void set_loved(const std::vector<TrackId>& ids, bool loved);
  void set_rating(TrackId id, int stars);
  void install_update(const QString& retry_note = {});
  // Tracks the player has open: the one playing and the one decoded ahead of it.
  std::unordered_set<std::int64_t> tracks_in_playback() const;
  void move_queue_rows(const std::vector<int>& rows, int before);  // saves, and mirrors to Last.fm
  // Playlists.
  void reload_playlists();
  void reload_playlist_tiles();
  // The playlist shown in the track list: the one open in the Playlists tab, while that tab is up.
  std::optional<PlaylistId> current_playlist() const;
  std::vector<TrackId> playlist_track_ids(PlaylistId id);
  void open_playlist(PlaylistId id);
  void close_playlist();
  void play_playlist(PlaylistId id, bool shuffle);
  std::optional<PlaylistId> new_playlist_dialog(const std::vector<TrackId>& tracks = {});
  void add_to_playlist(PlaylistId id, const std::vector<TrackId>& tracks);
  void add_playlist_menu(QMenu& menu, const std::vector<TrackId>& tracks);
  void show_playlist_menu(std::optional<PlaylistId> id, const QPoint& global);
  void move_playlist_rows(std::vector<int> rows, int before);
  void remove_playlist_rows(const std::vector<int>& rows);
  void import_m3u();
  void export_m3u(PlaylistId id);
  void equalizer_dialog();
  void apply_audio_settings();
  void build_sort_menu(QMenu* menu);
  EqualizerSettings equalizer_settings() const;
  void personalize_dialog();
  Personalization personalization() const;  // what is in effect now
  void apply_personalization(const Personalization& p, bool theme_too);
  void show_header_menu(const QPoint& pos);
  void add_folder_dialog();
  void on_scan_finished(int added, int updated, int missing, int errors, bool cancelled);

  AppServices& app_;
  QSettings& settings_;
  TrackCache cache_;
  CoverCache covers_;
  TrackTableModel model_;
  QueueModel queue_model_;
  PlaybackBridge bridge_;
  LibraryService library_;
  LastFmScrobbler lastfm_;
  LyricsService lyrics_;
  OnlineCoverService online_covers_;
  Updater updater_;
  QPushButton* update_button_ = nullptr;
#ifdef BH_HAS_MPRIS
  std::unique_ptr<MprisBridge> mpris_;
  QString mpris_art_url(ArtId art);
  ArtId mpris_art_id_;
  QString mpris_art_url_;
#endif

  NavTree* nav_;
  HomeView* home_;
  GenresView* genres_view_;
  std::vector<db::GenreCount> genres_;  // the tiles in the Genres view
  QLineEdit* search_;
  QTableView* table_;
  TileGrid* albums_grid_;
  AlbumTracksView* album_tracks_view_;
  NowPlayingStage* now_playing_stage_;
  QDialog* stage_dialog_ = nullptr;
  std::vector<AlbumSummary> albums_;
  QStackedWidget* views_;
  ViewSelector* view_selector_;
  QAction *tracks_view_action_, *album_tracks_view_action_, *covers_view_action_, *genres_view_action_, *now_playing_view_action_;
  QTableView* queue_view_;
  NowPlayingPanel* now_playing_;
  TransportBar* transport_;
  QWidget* empty_state_;
  QLabel *empty_title_, *empty_hint_, *queue_count_;
  std::optional<std::string> selected_genre_;  // the genre open in the Genres view
  ViewMode last_browse_mode_ = ViewMode::Tracks;  // where the sidebar takes you from Now Playing
  QPushButton* empty_add_;
  QAction *search_action_, *clear_action_;
  QLabel* status_label_;
  QProgressBar* progress_;
  QSplitter* main_split_;
  QAction *side_action_, *home_view_action_, *undo_tags_action_;
  Personalization prefs_;
  QPointer<PersonalizeDialog> personalize_;
  QPointer<EqualizerDialog> equalizer_;
  std::vector<std::pair<ReplayGainMode, QAction*>> rg_mode_actions_;
  QAction* prevent_clipping_action_ = nullptr;

  QTimer reload_timer_, search_timer_, tick_;
  SortField sort_field_ = SortField::Artist;
  bool sort_desc_ = false;
  bool user_sorted_ = false;
  bool artists_stale_ = true;  // the sidebar artist list needs rebuilding (search or library changed)
  std::uint64_t counted_tag_ = 0;
  std::uint64_t scrobbled_tag_ = 0;
  TrackId shown_track_;
  TrackId stage_track_;
  TrackId lastfm_announced_track_;
  // The open playlist: its kind, and for each visible row its index in the playlist (rows can be
  // a filtered subset while searching).
  bool playlist_manual_ = false;
  std::optional<PlaylistId> open_playlist_;
  std::vector<Playlist> playlists_;
  PlaylistsView* playlists_view_;
  PlaylistHead* playlist_head_;
  QAction* playlists_view_action_;
  ViewMode last_library_mode_ = ViewMode::Tracks;
  ArtistSort artist_sort_ = ArtistSort::NameAsc;
  AlbumSort album_sort_ = AlbumSort::ArtistTitle;
  GenreSort genre_sort_ = GenreSort::Biggest;
  PlaylistSort playlist_sort_ = PlaylistSort::NameAsc;
  bool hide_featured_ = false;
  std::vector<std::size_t> playlist_rows_;

  TagWriter tag_writer_;
  struct Mix {
    QString title, note;
    std::vector<TrackId> tracks;
  };
  std::vector<Mix> mixes_;
  std::vector<AlbumSummary> home_albums_[HomeView::RowCount];
  bool home_stale_ = true;
  bool home_empty_ = true;
  std::unique_ptr<MiniPlayer> mini_;
  FolderWatcher watcher_{this};
  int follow_ups_ = 0;  // scans still allowed to check that a copy in progress has finished
  QTimer session_timer_;
  bool endless_ = false;
  std::optional<std::chrono::steady_clock::time_point> sleep_at_;
  QPushButton* sleep_button_ = nullptr;
  std::vector<std::pair<int, QAction*>> sleep_actions_;
  QAction* stop_after_action_ = nullptr;
  std::vector<std::pair<std::string, ArtId>> artist_icons_wanted_;
};

}  // namespace bh::ui
