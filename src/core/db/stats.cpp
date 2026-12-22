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

// Every song played in the period, with its number of plays there as `n` (see ListeningStats).
std::string played_cte() {
  return std::string(
             "WITH dated AS (SELECT track_id, COUNT(*) AS n FROM play_event WHERE at >= ?1 AND at < ?2 GROUP BY track_id), "
             "played AS (SELECT * FROM (SELECT t.*, COALESCE(d.n, 0) AS dated_n, "
             "CASE WHEN t.date_added >= ?1 AND COALESCE(t.last_played, 0) < ?2 THEN MAX(t.play_count, COALESCE(d.n, 0)) "
             "ELSE COALESCE(d.n, 0) END AS n, ") +
         kArt + " AS cover FROM track t LEFT JOIN dated d ON d.track_id = t.id) WHERE n > 0) ";
}

}  // namespace

Result<ListeningStats> listening_stats(Database& db, Timestamp from_t, Timestamp to_t, int top) {
  const std::int64_t from = from_t.time_since_epoch().count(), to = to_t.time_since_epoch().count();
  const std::string plays = kPlays;
  ListeningStats s;

  const std::string played = played_cte();
  BH_TRY(rows(db,
              played + "SELECT COALESCE(SUM(n), 0), COALESCE(SUM(n * duration_ms), 0), COUNT(*), "
                       "COUNT(DISTINCT CASE WHEN album <> '' THEN lower(album_artist_key || char(31) || album) END), "
                       "COALESCE(SUM(n - dated_n), 0) FROM played",
              {from, to}, [&](Statement& r) {
                s.plays = r.i32(0);
                s.time = milliseconds{r.i64(1)};
                s.songs = r.i32(2);
                s.albums = r.i32(3);
                s.undated = r.i32(4);
              }));
  BH_TRY(rows(db, played + "SELECT COUNT(DISTINCT a.name) FROM played p JOIN track_artist a ON a.track_id = p.id", {from, to},
              [&](Statement& r) { s.artists = r.i32(0); }));
  // First heard in the period: added in it, or its first dated play is in it and none are undated.
  BH_TRY(rows(db,
              played + "SELECT COUNT(*) FROM played p WHERE p.date_added >= ?1 OR (p.play_count <= "
                       "(SELECT COUNT(*) FROM play_event e WHERE e.track_id = p.id) AND "
                       "(SELECT MIN(e.at) FROM play_event e WHERE e.track_id = p.id) >= ?1)",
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
  // MAX(n) makes SQLite take the other columns from the most played song.
  BH_TRY(rows(db,
              played + "SELECT title, replace(artists, char(31), ', '), n, n * duration_ms, cover, id FROM played "
                       "ORDER BY n DESC, last_played DESC LIMIT ?3",
              {from, to, top}, read_top(s.top_songs)));
  BH_TRY(rows(db,
              played + "SELECT a.name, '', SUM(n) AS total, SUM(n * duration_ms), cover, id, MAX(n) "
                       "FROM played p JOIN track_artist a ON a.track_id = p.id GROUP BY a.name COLLATE NOCASE "
                       "ORDER BY total DESC, SUM(n * duration_ms) DESC LIMIT ?3",
              {from, to, top}, read_top(s.top_artists)));
  BH_TRY(rows(db,
              played + "SELECT album, album_artist_key, SUM(n) AS total, SUM(n * duration_ms), cover, id, MAX(n) FROM played "
                       "WHERE album <> '' GROUP BY album_artist_key COLLATE NOCASE, album COLLATE NOCASE "
                       "ORDER BY total DESC, SUM(n * duration_ms) DESC LIMIT ?3",
              {from, to, top}, read_top(s.top_albums)));
  return s;
}

}  // namespace bh::db
