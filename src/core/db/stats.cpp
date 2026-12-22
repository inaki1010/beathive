#include "core/db/stats.hpp"

namespace bh::db {

namespace {

using std::chrono::milliseconds;

template <typename RowFn>
Result<void> rows(Database& db, const std::string& sql, std::initializer_list<std::int64_t> params, RowFn row) {
  auto st = db.prepare(sql);
  BH_TRY(st);
  int i = 1;
  for (auto p : params) st->bind(i++, p);
  for (;;) {
    auto r = st->step();
    BH_TRY(r);
    if (!*r) return {};
    row(*st);
  }
}

constexpr const char* kPlays = "FROM play_event e JOIN track t ON t.id = e.track_id WHERE e.at >= ?1 AND e.at < ?2";

constexpr const char* kArt =
    "COALESCE((SELECT c.art_id FROM album_cover c WHERE c.album_artist_key = t.album_artist_key AND c.album = t.album), t.art_id)";

}  // namespace

Result<ListeningStats> listening_stats(Database& db, Timestamp from_t, Timestamp to_t, int top) {
  const std::int64_t from = from_t.time_since_epoch().count(), to = to_t.time_since_epoch().count();
  const std::string plays = kPlays;
  ListeningStats s;

  BH_TRY(rows(db,
              "SELECT COUNT(*), COALESCE(SUM(t.duration_ms), 0), COUNT(DISTINCT t.id), "
              "COUNT(DISTINCT CASE WHEN t.album <> '' THEN lower(t.album_artist_key || char(31) || t.album) END) " + plays,
              {from, to}, [&](Statement& r) {
                s.plays = r.i32(0);
                s.time = milliseconds{r.i64(1)};
                s.songs = r.i32(2);
                s.albums = r.i32(3);
              }));
  BH_TRY(rows(db,
              "SELECT COUNT(DISTINCT a.name) FROM play_event e JOIN track_artist a ON a.track_id = e.track_id "
              "WHERE e.at >= ?1 AND e.at < ?2",
              {from, to}, [&](Statement& r) { s.artists = r.i32(0); }));
  // A song whose count exceeds its dated plays was heard before the history began: not a first play.
  BH_TRY(rows(db,
              "SELECT COUNT(*) FROM (SELECT e.track_id, MIN(e.at) AS first, COUNT(*) AS n FROM play_event e GROUP BY e.track_id) f "
              "JOIN track t ON t.id = f.track_id WHERE f.first >= ?1 AND f.first < ?2 AND t.play_count <= f.n",
              {from, to}, [&](Statement& r) { s.first_plays = r.i32(0); }));
  BH_TRY(rows(db, "SELECT CAST(strftime('%H', e.at, 'unixepoch', 'localtime') AS INTEGER), COUNT(*) " + plays + " GROUP BY 1",
              {from, to}, [&](Statement& r) {
                if (const int h = r.i32(0); h >= 0 && h < 24) s.by_hour[static_cast<std::size_t>(h)] = r.i32(1);
              }));
  BH_TRY(rows(db, "SELECT date(e.at, 'unixepoch', 'localtime') AS d, COUNT(*), SUM(t.duration_ms) " + plays + " GROUP BY d ORDER BY d",
              {from, to}, [&](Statement& r) { s.days.push_back({r.text(0), r.i32(1), milliseconds{r.i64(2)}}); }));

  // The streak looks past the period: it is about now. Julian day numbers make "the day before" exact.
  std::int64_t expect = 0, today = 0;
  BH_TRY(rows(db, "SELECT CAST(julianday(date(?1, 'unixepoch', 'localtime')) + 0.5 AS INTEGER)", {to - 1},
              [&](Statement& r) { today = r.i64(0); }));
  bool broken = false;
  BH_TRY(rows(db,
              "SELECT DISTINCT CAST(julianday(date(at, 'unixepoch', 'localtime')) + 0.5 AS INTEGER) AS d "
              "FROM play_event WHERE at < ?1 ORDER BY d DESC LIMIT 4000",
              {to}, [&](Statement& r) {
                const std::int64_t d = r.i64(0);
                if (broken) return;
                if (s.streak_days == 0 ? d < today - 1 : d != expect) {
                  broken = true;
                  return;
                }
                ++s.streak_days;
                expect = d - 1;
              }));

  auto read_top = [&](std::vector<ListeningStats::Top>& out) {
    return [&out](Statement& r) {
      out.push_back({r.text(0), r.text(1), r.i32(2), milliseconds{r.i64(3)}, ArtId{r.is_null(4) ? 0 : r.i64(4)}, TrackId{r.i64(5)}});
    };
  };
  const std::string art = kArt;
  // Count per song first, then per artist or album; MAX(n) makes SQLite take the other columns
  // from the most played song.
  const std::string per_song = "SELECT t.*, COUNT(*) AS n, " + art + " AS cover " + plays + " GROUP BY t.id";
  BH_TRY(rows(db,
              "SELECT title, replace(artists, char(31), ', '), n, n * duration_ms, cover, id FROM (" + per_song +
                  ") ORDER BY n DESC, last_played DESC LIMIT ?3",
              {from, to, top}, read_top(s.top_songs)));
  BH_TRY(rows(db,
              "SELECT a.name, '', SUM(n) AS total, SUM(n * duration_ms), cover, id, MAX(n) FROM (" + per_song +
                  ") p JOIN track_artist a ON a.track_id = p.id GROUP BY a.name COLLATE NOCASE "
                  "ORDER BY total DESC, SUM(n * duration_ms) DESC LIMIT ?3",
              {from, to, top}, read_top(s.top_artists)));
  BH_TRY(rows(db,
              "SELECT album, album_artist_key, SUM(n) AS total, SUM(n * duration_ms), cover, id, MAX(n) FROM (" + per_song +
                  ") WHERE album <> '' GROUP BY album_artist_key COLLATE NOCASE, album COLLATE NOCASE "
                  "ORDER BY total DESC, SUM(n * duration_ms) DESC LIMIT ?3",
              {from, to, top}, read_top(s.top_albums)));
  return s;
}

}  // namespace bh::db
