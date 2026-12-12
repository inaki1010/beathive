#include "core/model/track.hpp"

#include "core/util/text.hpp"

namespace bh {

std::string TagData::artist_display() const { return text::join(artists); }
std::string TagData::genre_display() const { return text::join(genres); }
std::string TagData::album_artist_display() const {
  return album_artists.empty() ? artist_display() : text::join(album_artists);
}

bool TagPatch::empty() const {
  return !title && !artists && !album && !album_artists && !genres && !composers && !comment &&
         !track_no && !track_total && !disc_no && !disc_total && !year;
}

void TagPatch::apply_to(TagData& t) const {
  if (title) t.title = *title;
  if (artists) t.artists = *artists;
  if (album) t.album = *album;
  if (album_artists) t.album_artists = *album_artists;
  if (genres) t.genres = *genres;
  if (composers) t.composers = *composers;
  if (comment) t.comment = *comment;
  if (track_no) t.track_no = track_no;
  if (track_total) t.track_total = track_total;
  if (disc_no) t.disc_no = disc_no;
  if (disc_total) t.disc_total = disc_total;
  if (year) t.year = year;
}

AlbumKey album_key_of(const Track& t) {
  return {t.tags.album_artist_display(), t.tags.album};
}

namespace {

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string_view trim_artist(std::string_view s) {
  auto junk = [](char c) { return c == ' ' || c == '\t' || c == ',' || c == '-' || c == '&'; };
  while (!s.empty() && junk(s.front())) s.remove_prefix(1);
  while (!s.empty() && junk(s.back())) s.remove_suffix(1);
  return s;
}

// Length of the marker at s[i] ("feat. " etc., including the trailing space), or 0.
std::size_t marker_at(std::string_view s, std::size_t i) {
  static constexpr std::string_view kMarkers[] = {"featuring", "feat.", "feat", "ft.", "ft"};
  for (auto m : kMarkers) {
    if (s.size() - i <= m.size()) continue;  // need at least one char after the marker
    bool match = true;
    for (std::size_t k = 0; k < m.size() && match; ++k) match = lower(s[i + k]) == m[k];
    if (match && s[i + m.size()] == ' ') return m.size() + 1;
  }
  return 0;
}

void push_unique(std::vector<std::string>& out, std::string_view name) {
  if (name.empty()) return;
  for (const auto& o : out)
    if (text::equals_ci(o, name)) return;
  out.emplace_back(name);
}

}  // namespace

FeaturedSplit split_featured_artist(std::string_view s) {
  for (std::size_t i = 1; i < s.size(); ++i) {
    const char before = s[i - 1];
    if (before != ' ' && before != '(' && before != '[') continue;
    const std::size_t len = marker_at(s, i);
    if (!len) continue;
    std::string_view head = s.substr(0, i);
    std::string_view guests = s.substr(i + len);
    std::string_view tail;
    if (before == '(' || before == '[') {
      head.remove_suffix(1);
      const auto close = guests.find(before == '(' ? ')' : ']');
      if (close != std::string_view::npos) {
        tail = trim_artist(guests.substr(close + 1));
        guests = guests.substr(0, close);
      }
    } else if (!guests.empty() && (guests.back() == ')' || guests.back() == ']')) {
      guests.remove_suffix(1);  // "X (Remix) ft. Y)" style leftovers
    }
    FeaturedSplit out;
    out.main = std::string(trim_artist(head));
    if (!tail.empty()) out.main += std::string(" ") + std::string(tail);
    if (out.main.empty()) continue;  // "Ft. Something" is a name, not a feature
    for (const auto& g : text::split_multi(guests, ",&")) push_unique(out.featured, trim_artist(g));
    return out;
  }
  return {std::string(s), {}};
}

bool fix_featured_artists(TagData& t) {
  std::vector<std::string> mains, guests;
  for (const auto& a : t.artists) {
    auto split = split_featured_artist(a);
    push_unique(mains, split.main);
    for (const auto& g : split.featured) push_unique(guests, g);
  }
  std::vector<std::string> artists = mains;
  for (const auto& g : guests) push_unique(artists, g);

  std::vector<std::string> album_artists;
  for (const auto& a : t.album_artists) push_unique(album_artists, split_featured_artist(a).main);
  if (album_artists.empty() && !guests.empty()) album_artists = mains;

  if (artists == t.artists && album_artists == t.album_artists) return false;
  t.artists = std::move(artists);
  t.album_artists = std::move(album_artists);
  return true;
}

}  // namespace bh
