#pragma once
#include <optional>
#include <vector>

#include "core/db/sqlite.hpp"
#include "core/model/ids.hpp"
#include "core/model/track.hpp"

namespace bh::db {

// The covers the user picked for albums and songs, and the images they added to an album's
// choices. A song's choice beats its album's, which beats the cover the scanner found.
class CoverRepo {
 public:
  explicit CoverRepo(Database& db) : db_(db) {}

  Result<std::optional<ArtId>> album_choice(const AlbumKey& album);
  Result<void> set_album_choice(const AlbumKey& album, ArtId art);  // 0 clears it
  Result<std::optional<ArtId>> track_choice(TrackId track);
  Result<void> set_track_choice(TrackId track, ArtId art);  // 0 clears it

  Result<void> add_album_image(const AlbumKey& album, ArtId art);
  Result<std::vector<ArtId>> album_images(const AlbumKey& album);
  // Takes an added image out of the album's choices (and stops using it if it was chosen).
  Result<void> remove_album_image(const AlbumKey& album, ArtId art);

  // The cover the scanner found for a track (embedded or next to it), ignoring any choice.
  Result<std::optional<ArtId>> scanned_art(TrackId track);

 private:
  Database& db_;
};

}  // namespace bh::db
