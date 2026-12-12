#include "core/db/cover_repo.hpp"

namespace bh::db {

namespace {
Result<std::optional<ArtId>> single_art(Statement& st) {
  auto row = st.step();
  BH_TRY(row);
  if (!*row || st.is_null(0)) return std::optional<ArtId>{};
  return std::optional<ArtId>{ArtId{st.i64(0)}};
}
}  // namespace

Result<std::optional<ArtId>> CoverRepo::album_choice(const AlbumKey& album) {
  auto st = db_.prepare("SELECT art_id FROM album_cover WHERE album_artist_key = ? AND album = ?");
  BH_TRY(st);
  st->bind(1, std::string_view(album.album_artist)).bind(2, std::string_view(album.album));
  return single_art(*st);
}

Result<void> CoverRepo::set_album_choice(const AlbumKey& album, ArtId art) {
  auto st = art ? db_.prepare(
                      "INSERT INTO album_cover (album_artist_key, album, art_id) VALUES (?, ?, ?) "
                      "ON CONFLICT(album_artist_key, album) DO UPDATE SET art_id = excluded.art_id")
                : db_.prepare("DELETE FROM album_cover WHERE album_artist_key = ? AND album = ?");
  BH_TRY(st);
  st->bind(1, std::string_view(album.album_artist)).bind(2, std::string_view(album.album));
  if (art) st->bind(3, art.value);
  return st->run();
}

Result<std::optional<ArtId>> CoverRepo::track_choice(TrackId track) {
  auto st = db_.prepare("SELECT art_id FROM track_cover WHERE track_id = ?");
  BH_TRY(st);
  st->bind(1, track.value);
  return single_art(*st);
}

Result<void> CoverRepo::set_track_choice(TrackId track, ArtId art) {
  auto st = art ? db_.prepare(
                      "INSERT INTO track_cover (track_id, art_id) VALUES (?, ?) "
                      "ON CONFLICT(track_id) DO UPDATE SET art_id = excluded.art_id")
                : db_.prepare("DELETE FROM track_cover WHERE track_id = ?");
  BH_TRY(st);
  st->bind(1, track.value);
  if (art) st->bind(2, art.value);
  return st->run();
}

Result<void> CoverRepo::add_album_image(const AlbumKey& album, ArtId art) {
  auto st = db_.prepare("INSERT OR IGNORE INTO album_cover_image (album_artist_key, album, art_id) VALUES (?, ?, ?)");
  BH_TRY(st);
  st->bind(1, std::string_view(album.album_artist)).bind(2, std::string_view(album.album)).bind(3, art.value);
  return st->run();
}

Result<void> CoverRepo::remove_album_image(const AlbumKey& album, ArtId art) {
  auto st = db_.prepare("DELETE FROM album_cover_image WHERE album_artist_key = ? AND album = ? AND art_id = ?");
  BH_TRY(st);
  st->bind(1, std::string_view(album.album_artist)).bind(2, std::string_view(album.album)).bind(3, art.value);
  BH_TRY(st->run());
  auto chosen = album_choice(album);
  BH_TRY(chosen);
  if (*chosen && **chosen == art) BH_TRY(set_album_choice(album, ArtId{}));
  auto tracks = db_.prepare(
      "DELETE FROM track_cover WHERE art_id = ? AND track_id IN "
      "(SELECT id FROM track WHERE album_artist_key = ? AND album = ?)");
  BH_TRY(tracks);
  tracks->bind(1, art.value).bind(2, std::string_view(album.album_artist)).bind(3, std::string_view(album.album));
  return tracks->run();
}

Result<std::vector<ArtId>> CoverRepo::album_images(const AlbumKey& album) {
  auto st = db_.prepare("SELECT art_id FROM album_cover_image WHERE album_artist_key = ? AND album = ? ORDER BY rowid");
  BH_TRY(st);
  st->bind(1, std::string_view(album.album_artist)).bind(2, std::string_view(album.album));
  std::vector<ArtId> out;
  for (;;) {
    auto row = st->step();
    BH_TRY(row);
    if (!*row) break;
    out.emplace_back(st->i64(0));
  }
  return out;
}

Result<std::optional<ArtId>> CoverRepo::scanned_art(TrackId track) {
  auto st = db_.prepare("SELECT art_id FROM track WHERE id = ?");
  BH_TRY(st);
  st->bind(1, track.value);
  return single_art(*st);
}

}  // namespace bh::db
