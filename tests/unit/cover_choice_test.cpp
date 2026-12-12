#include <catch2/catch_test_macros.hpp>

#include "core/db/art_repo.hpp"
#include "core/db/cover_repo.hpp"
#include "core/db/query.hpp"
#include "core/db/track_repo.hpp"
#include "core/library/cover_choices.hpp"
#include "db_test_util.hpp"
#include "fs_test_util.hpp"

using namespace bh;
using namespace bh::testutil;

TEST_CASE("cover choices: a song's choice beats its album's, which beats the scanned cover") {
  auto d = open_db();
  db::TrackRepo repo(d);
  db::ArtRepo art(d);
  const ArtId scanned = *art.get_or_create("scanned", "file:/m/a/cover.jpg");
  const ArtId album_pick = *art.get_or_create("album", "file:/m/a/back.jpg");
  const ArtId song_pick = *art.get_or_create("song", "file:/m/a/single.jpg");
  auto t1 = make_track("/m/a/1.flac", "One", {"A"}, "Album");
  auto t2 = make_track("/m/a/2.flac", "Two", {"A"}, "Album");
  t1.art = t2.art = scanned;
  REQUIRE(repo.upsert(t1));
  REQUIRE(repo.upsert(t2));
  const TrackId id1 = (*repo.find_by_path("/m/a/1.flac"))->id, id2 = (*repo.find_by_path("/m/a/2.flac"))->id;
  auto shown = [&](TrackId id) { return (*repo.get(id))->art; };
  auto album_tile = [&] { return (*db::Query(d).albums({}))[0].art; };

  db::CoverRepo covers(d);
  const AlbumKey album{"A", "Album"};
  REQUIRE(covers.set_album_choice(album, album_pick));
  CHECK(shown(id1) == album_pick);
  CHECK(shown(id2) == album_pick);
  CHECK(album_tile() == album_pick);

  REQUIRE(covers.set_track_choice(id2, song_pick));
  CHECK(shown(id2) == song_pick);
  CHECK(shown(id1) == album_pick);
  CHECK(album_tile() == album_pick);  // a song's own cover doesn't change its album's tile

  REQUIRE(repo.set_art(id1, scanned));  // a rescan touches only the scanned cover
  CHECK(shown(id1) == album_pick);
  CHECK(*covers.scanned_art(id1) == scanned);

  REQUIRE(covers.set_album_choice(album, ArtId{}));
  REQUIRE(covers.set_track_choice(id2, ArtId{}));
  CHECK(shown(id1) == scanned);
  CHECK(shown(id2) == scanned);
  CHECK(album_tile() == scanned);
}

TEST_CASE("cover choices: candidates are the scanned covers, every image beside the music, and added images") {
  TempDir dir("cover_choices");
  const auto music = dir.path / "Album";
  std::filesystem::create_directories(music);
  write_image(music / "cover.jpg", 'a');
  write_image(music / "back.jpg", 'b');
  write_image(music / "copy of cover.jpg", 'a');  // same image as cover.jpg: listed once
  write_image(dir.path / "elsewhere.png", 'c');

  auto d = open_db();
  db::TrackRepo repo(d);
  auto t = make_track((music / "1.flac").string(), "One", {"A"}, "Album");
  REQUIRE(repo.upsert(t));
  const Track track = **repo.find_by_path((music / "1.flac").string());
  const AlbumKey album{"A", "Album"};

  auto found = library::cover_candidates(d, {track}, album);
  REQUIRE(found);
  REQUIRE(found->size() == 2);
  CHECK((*found)[0].label == "back.jpg");
  CHECK((*found)[1].label == "copy of cover.jpg");  // the first file seen with that image names it

  auto added = library::add_cover_image(d, album, dir.path / "elsewhere.png");
  REQUIRE(added);
  found = library::cover_candidates(d, {track}, album);
  REQUIRE(found->size() == 3);
  CHECK(found->back().label == "Added: elsewhere.png");

  REQUIRE(db::CoverRepo(d).set_album_choice(album, added->art));
  found = library::cover_candidates(d, {track}, album);
  CHECK(found->front().art == added->art);  // the current choice leads
}
