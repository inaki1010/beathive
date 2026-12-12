#include "core/library/cover_choices.hpp"

#include <algorithm>
#include <fstream>
#include <map>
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

  // Where each image is now, to label it by that rather than by where it was first seen.
  std::map<std::int64_t, std::vector<const Track*>> embedded_in;  // art -> songs embedding it
  for (const Track& t : tracks)
    if (auto s = covers.scanned_art(t.id); s && *s && t.tags.has_embedded_art) embedded_in[(*s)->value].push_back(&t);
  std::map<std::int64_t, std::string> file_name;  // art -> an image file next to the music
  std::vector<ArtId> folder_images;
  std::set<fs::path> dirs;
  for (const Track& t : tracks) dirs.insert(t.file.path.parent_path());
  for (const auto& dir : dirs)
    for (const auto& image : list_cover_images(dir))
      if (auto id = art_for_file(art, image)) {
        folder_images.push_back(*id);
        file_name.emplace(id->value, to_utf8(image.filename()));
      }
  auto added = covers.album_images(album);
  BH_TRY(added);
  const std::set<std::int64_t> added_ids = [&] {
    std::set<std::int64_t> ids;
    for (ArtId id : *added) ids.insert(id.value);
    return ids;
  }();

  auto label = [&](ArtId id) -> std::string {
    if (auto e = embedded_in.find(id.value); e != embedded_in.end()) {
      const auto n = e->second.size();
      if (n == 1) return "Embedded in " + to_utf8(e->second.front()->file.path.filename());
      if (n == tracks.size()) return "Embedded in all " + std::to_string(n) + " songs";
      return "Embedded in " + std::to_string(n) + " songs";
    }
    if (auto f = file_name.find(id.value); f != file_name.end()) return f->second;
    if (added_ids.contains(id.value)) {
      if (auto paths = art.file_paths(id); paths && !paths->empty())
        return "Added: " + to_utf8(path_from_utf8(paths->back()).filename());
      return "Added image";
    }
    return label_for(art, id);
  };

  std::vector<CoverCandidate> out;
  std::set<std::int64_t> seen;
  auto add = [&](ArtId id) {
    if (!id || !seen.insert(id.value).second) return;
    out.push_back({id, label(id), added_ids.contains(id.value)});
  };
  // What is chosen now comes first, so the picker opens on it.
  if (auto c = covers.album_choice(album); c && *c) add(**c);
  for (const Track& t : tracks)
    if (auto c = covers.track_choice(t.id); c && *c) add(**c);
  // What the scanner found for each song (its embedded cover, or its folder's).
  for (const Track& t : tracks)
    if (auto s = covers.scanned_art(t.id); s && *s) add(**s);
  for (ArtId id : folder_images) add(id);  // every image next to the music
  for (ArtId id : *added) add(id);         // and the ones added by hand
  return out;
}

Result<void> remove_cover_image(db::Database& db, const AlbumKey& album, ArtId art) {
  return db::CoverRepo(db).remove_album_image(album, art);
}

Result<CoverCandidate> add_cover_image(db::Database& db, const AlbumKey& album, const fs::path& image) {
  db::ArtRepo art(db);
  auto id = art_for_file(art, image);
  BH_TRY(id);
  BH_TRY(db::CoverRepo(db).add_album_image(album, *id));
  return CoverCandidate{*id, "Added: " + to_utf8(image.filename()), true};
}

}  // namespace bh::library
