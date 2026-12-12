#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include "core/db/sqlite.hpp"
#include "core/model/track.hpp"

namespace bh::library {

// One cover the user can pick for an album or a song.
struct CoverCandidate {
  ArtId art;
  std::string label;       // where it is: "Embedded in all 12 songs", "cover.jpg", "Added: scan.png"
  bool removable = false;  // added by hand, so it can be taken out of the choices
};

// Every cover that could stand for `tracks` (an album's tracks, or one song): the covers the
// scanner found (embedded or next to the music), every image in the music's folders, and the
// images the user added to `album`. Image files become art rows as needed; nothing is written
// to the music files. Duplicates (the same image found twice) appear once.
Result<std::vector<CoverCandidate>> cover_candidates(db::Database& db, const std::vector<Track>& tracks, const AlbumKey& album);

// Takes an image the user added back out of `album`'s choices.
Result<void> remove_cover_image(db::Database& db, const AlbumKey& album, ArtId art);

// Registers an image file (anywhere) as a choice for `album`.
Result<CoverCandidate> add_cover_image(db::Database& db, const AlbumKey& album, const std::filesystem::path& image);

}  // namespace bh::library
