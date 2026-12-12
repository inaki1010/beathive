#include "core/library/cover_choices.hpp"

#include <algorithm>
#include <fstream>
#include <set>

#include "core/db/art_repo.hpp"
#include "core/db/cover_repo.hpp"
#include "core/library/cover_finder.hpp"
#include "core/util/hash.hpp"
#include "core/util/paths.hpp"

namespace bh::library {

namespace fs = std::filesystem;

namespace {

constexpr std::uintmax_t kMaxImageBytes = 20u << 20;

// The art row for an image file, hashing it only when it is new or has changed.
Result<ArtId> art_for_file(db::ArtRepo& art, const fs::path& image) {
  std::error_code ec;
  const auto size = fs::file_size(image, ec);
  if (ec || size == 0 || size > kMaxImageBytes) return std::unexpected(Error{ErrorCode::Io, "not a usable image file"});
  const auto mtime = std::chrono::duration_cast<std::chrono::seconds>(fs::last_write_time(image, ec).time_since_epoch()).count();
  const std::string key = to_utf8(image);
  auto known = art.find_file(key, static_cast<std::int64_t>(size), mtime);
  BH_TRY(known);
  if (*known) return **known;
  std::ifstream in(image, std::ios::binary);
  std::vector<unsigned char> buf(size);
  if (!in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size)))
    return std::unexpected(Error{ErrorCode::Io, "could not read the image"});
  auto id = art.get_or_create(content_hash(buf), "file:" + key);
  BH_TRY(id);
  BH_TRY(art.remember_file(key, static_cast<std::int64_t>(size), mtime, *id));
  return *id;
}

std::string label_for(db::ArtRepo& art, ArtId id) {
  auto src = art.source(id);
  if (!src || !*src) return "Image";
  const std::string& s = **src;
  if (s.starts_with("embedded:")) return "Embedded in " + to_utf8(path_from_utf8(s.substr(9)).filename());
  if (s.starts_with("file:")) return to_utf8(path_from_utf8(s.substr(5)).filename());
  return "Image";
}

}  // namespace

Result<std::vector<CoverCandidate>> cover_candidates(db::Database& db, const std::vector<Track>& tracks, const AlbumKey& album) {
  db::ArtRepo art(db);
  db::CoverRepo covers(db);
  std::vector<CoverCandidate> out;
  std::set<std::int64_t> seen;
  auto add = [&](ArtId id, std::string label) {
    if (!id || !seen.insert(id.value).second) return;
    out.push_back({id, label.empty() ? label_for(art, id) : std::move(label)});
  };

  // What is chosen now comes first, so the picker opens on it.
  if (auto c = covers.album_choice(album); c && *c) add(**c, {});
  for (const Track& t : tracks)
    if (auto c = covers.track_choice(t.id); c && *c) add(**c, {});
  // What the scanner found for each song (its embedded cover, or its folder's).
  for (const Track& t : tracks)
    if (auto s = covers.scanned_art(t.id); s && *s) add(**s, {});
  // Every image next to the music.
  std::set<fs::path> dirs;
  for (const Track& t : tracks) dirs.insert(t.file.path.parent_path());
  for (const auto& dir : dirs)
    for (const auto& image : list_cover_images(dir))
      if (auto id = art_for_file(art, image)) add(*id, {});
  // Images added by hand.
  auto added = covers.album_images(album);
  BH_TRY(added);
  for (ArtId id : *added) add(id, "Added: " + label_for(art, id));
  return out;
}

Result<CoverCandidate> add_cover_image(db::Database& db, const AlbumKey& album, const fs::path& image) {
  db::ArtRepo art(db);
  auto id = art_for_file(art, image);
  BH_TRY(id);
  BH_TRY(db::CoverRepo(db).add_album_image(album, *id));
  return CoverCandidate{*id, "Added: " + to_utf8(image.filename())};
}

}  // namespace bh::library
