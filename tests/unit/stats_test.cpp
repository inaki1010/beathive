#include "core/db/stats.hpp"

#include <catch2/catch_test_macros.hpp>
#include <numeric>

#include "db_test_util.hpp"

using namespace bh;
using namespace bh::testutil;
using namespace std::chrono_literals;

TEST_CASE("listening stats count plays, time and favourites within the period") {
  auto d = open_db();
  db::TrackRepo repo(d);
  auto a = make_track("/m/a.flac", "A", {"X", "Guest"}, "One");
  a.tags.album_artists = {"X"};
  auto b = make_track("/m/b.flac", "B", {"X"}, "One");
  auto c = make_track("/m/c.flac", "C", {"Y"}, "Two");
  for (auto* t : {&a, &b, &c}) REQUIRE(repo.upsert(*t));

  const Timestamp now{std::chrono::seconds{1'750'000'000}};
  REQUIRE(repo.record_play(c.id, now - 24h * 40));  // outside the period
  for (int i = 0; i < 3; ++i) REQUIRE(repo.record_play(a.id, now - 1h * i));
  REQUIRE(repo.record_play(b.id, now - 24h));
  REQUIRE(repo.record_play(c.id, now - 48h));

  auto s = db::listening_stats(d, now - 24h * 30, now + 1s);
  REQUIRE(s);
  CHECK(s->plays == 5);
  CHECK(s->time == 5 * 180'000ms);
  CHECK(s->songs == 3);
  CHECK(s->albums == 2);
  CHECK(s->artists == 3);
  CHECK(s->first_plays == 2);  // C was first heard before the period
  CHECK(s->streak_days >= 3);
  CHECK(std::accumulate(s->by_hour.begin(), s->by_hour.end(), 0) == 5);
  int by_day = 0;
  for (auto& day : s->days) by_day += day.plays;
  CHECK(by_day == 5);

  REQUIRE(s->top_songs.size() == 3);
  CHECK(s->top_songs[0].name == "A");
  CHECK(s->top_songs[0].detail == "X, Guest");
  CHECK(s->top_songs[0].plays == 3);
  REQUIRE(s->top_artists.size() == 3);
  CHECK(s->top_artists[0].name == "X");
  CHECK(s->top_artists[0].plays == 4);
  CHECK(s->top_artists[0].track == a.id);
  REQUIRE(s->top_albums.size() == 2);
  CHECK(s->top_albums[0].name == "One");
  CHECK(s->top_albums[0].plays == 4);
}

TEST_CASE("listening stats of an empty history are all zero") {
  auto d = open_db();
  auto s = db::listening_stats(d, Timestamp{}, Timestamp{1'750'000'000s});
  REQUIRE(s);
  CHECK(s->plays == 0);
  CHECK(s->streak_days == 0);
  CHECK(s->days.empty());
}

TEST_CASE("similar songs share a genre or artist, skip exclusions, and spread over artists") {
  auto d = open_db();
  db::TrackRepo repo(d);
  auto seed = make_track("/m/seed.flac", "Seed", {"X"}, "One", {"Jazz"}, 2000);
  REQUIRE(repo.upsert(seed));
  std::vector<TrackId> metal, jazz;
  for (int i = 0; i < 30; ++i) {
    const auto n = std::to_string(i);
    auto j = make_track("/m/j" + n, "J" + n, {"J" + std::to_string(i % 6)}, "J", {"Jazz"}, 2001);
    auto m = make_track("/m/m" + n, "M" + n, {"M" + n}, "M", {"Metal"}, 1980);
    REQUIRE(repo.upsert(j));
    REQUIRE(repo.upsert(m));
    jazz.push_back(j.id);
    metal.push_back(m.id);
  }
  auto got = db::Query(d).similar(seed.id, {jazz[0], jazz[1]}, 8);
  REQUIRE(got);
  REQUIRE(got->size() == 8);
  std::map<std::int64_t, int> per_artist;
  for (auto id : *got) {
    CHECK(id != seed.id);
    CHECK(id != jazz[0]);
    CHECK(id != jazz[1]);
    const auto at = std::ranges::find(jazz, id);
    REQUIRE(at != jazz.end());
    ++per_artist[(at - jazz.begin()) % 6];
  }
  for (auto& [artist, n] : per_artist) CHECK(n <= 2);
  // More than there are related songs: tops up instead of coming back short.
  auto many = db::Query(d).similar(seed.id, {}, 40);
  REQUIRE(many);
  CHECK(many->size() == 40);
}

TEST_CASE("genre overview and artist art agree with the browse lists") {
  auto d = open_db();
  db::TrackRepo repo(d);
  REQUIRE(d.exec("INSERT INTO art (id, hash) VALUES (5, 'a'), (6, 'b')"));
  auto a = make_track("/m/a", "A", {"X"}, "One", {"Jazz"});
  auto b = make_track("/m/b", "B", {"X"}, "One", {"jazz"});
  auto c = make_track("/m/c", "C", {"x"}, "Two", {"Jazz", "Pop"});
  b.art = a.art = ArtId{6};
  c.art = ArtId{5};
  for (auto* t : {&a, &b, &c}) {
    const ArtId art = t->art;
    REQUIRE(repo.upsert(*t));
    REQUIRE(repo.set_art(t->id, art));
  }
  auto g = db::Query(d).genre_overview({});
  REQUIRE(g);
  auto plain = db::Query(d).genres({});
  REQUIRE(g->size() == 2);
  REQUIRE(plain->size() == 2);
  for (std::size_t i = 0; i < 2; ++i) {
    CHECK((*g)[i].name == (*plain)[i].name);
    CHECK((*g)[i].track_count == (*plain)[i].track_count);
  }
  CHECK((*g)[0].album_count == 2);
  CHECK((*g)[0].art == std::vector<ArtId>{ArtId{6}, ArtId{5}});  // the bigger album first
  auto art = db::Query(d).artist_art({});
  REQUIRE(art);
  CHECK(art->at("x") == ArtId{6});  // "One" before "Two"
}

TEST_CASE("plays counted before the history began are used where they must belong") {
  auto d = open_db();
  db::TrackRepo repo(d);
  const Timestamp now{1'750'000'000s};
  auto recent = make_track("/m/a", "Recent", {"X"}, "One");
  recent.lib.date_added = now - 24h * 10;
  auto old = make_track("/m/b", "Old", {"Y"}, "Two");
  old.lib.date_added = now - 24h * 400;
  for (auto* t : {&recent, &old}) REQUIRE(repo.upsert(*t));
  // As an upgraded library looks: the full count, but only the latest play dated.
  REQUIRE(d.exec("UPDATE track SET play_count = 7, last_played = " + std::to_string((now - 24h).time_since_epoch().count())));
  REQUIRE(d.exec("INSERT INTO play_event SELECT id, last_played FROM track"));

  auto month = db::listening_stats(d, now - 24h * 30, now + 1s);
  REQUIRE(month);
  REQUIRE(month->top_songs.size() == 2);
  CHECK(month->top_songs[0].name == "Recent");
  CHECK(month->top_songs[0].plays == 7);  // added this month, so all seven were this month
  CHECK(month->top_songs[1].plays == 1);  // the other six could be from any time
  CHECK(month->plays == 8);
  CHECK(month->undated == 6);
  CHECK(month->first_plays == 1);

  auto week = db::listening_stats(d, now - 24h * 7, now + 1s);
  CHECK(week->plays == 2);
  CHECK(week->undated == 0);
  auto ever = db::listening_stats(d, Timestamp{}, now + 1s);
  CHECK(ever->plays == 14);
  CHECK(ever->undated == 12);
}
