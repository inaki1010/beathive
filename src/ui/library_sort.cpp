#include "ui/library_sort.hpp"

#include <QCollator>
#include <algorithm>

#include "ui/qt_util.hpp"

namespace bh::ui {

namespace {
int compare(const std::string& a, const std::string& b) {
  static const QCollator collator = [] {
    QCollator c;
    c.setCaseSensitivity(Qt::CaseInsensitive);
    c.setNumericMode(true);
    return c;
  }();
  return collator.compare(qs(a), qs(b));
}
// Unknown values (empty names, no year) go last whichever way the list runs.
bool empty_last(const std::string& a, const std::string& b, bool& decided) {
  decided = a.empty() != b.empty();
  return decided && b.empty();
}
}  // namespace

void sort_artists(std::vector<ArtistSummary>& v, ArtistSort s) {
  std::stable_sort(v.begin(), v.end(), [s](const ArtistSummary& a, const ArtistSummary& b) {
    bool decided = false;
    const bool unknown = empty_last(a.name, b.name, decided);
    if (decided) return unknown;
    switch (s) {
      case ArtistSort::NameDesc: return compare(a.name, b.name) > 0;
      case ArtistSort::MostTracks:
        if (a.track_count != b.track_count) return a.track_count > b.track_count;
        break;
      case ArtistSort::MostAlbums:
        if (a.album_count != b.album_count) return a.album_count > b.album_count;
        break;
      case ArtistSort::NameAsc: break;
    }
    return compare(a.name, b.name) < 0;
  });
}

void sort_albums(std::vector<AlbumSummary>& v, AlbumSort s) {
  std::stable_sort(v.begin(), v.end(), [s](const AlbumSummary& a, const AlbumSummary& b) {
    auto by_title = [&] { return compare(a.key.album, b.key.album) < 0; };
    auto by_artist = [&](auto then) {
      bool decided = false;
      const bool unknown = empty_last(a.key.album_artist, b.key.album_artist, decided);
      if (decided) return unknown;
      if (const int c = compare(a.key.album_artist, b.key.album_artist)) return c < 0;
      return then();
    };
    auto by_year = [&](bool newest) {
      if (a.year.has_value() != b.year.has_value()) return a.year.has_value();  // undated last
      if (a.year && *a.year != *b.year) return newest ? *a.year > *b.year : *a.year < *b.year;
      return by_title();
    };
    switch (s) {
      case AlbumSort::ArtistTitle: return by_artist(by_title);
      case AlbumSort::ArtistYear: return by_artist([&] { return by_year(false); });
      case AlbumSort::TitleAsc: return by_title();
      case AlbumSort::TitleDesc: return compare(a.key.album, b.key.album) > 0;
      case AlbumSort::Newest: return by_year(true);
      case AlbumSort::Oldest: return by_year(false);
      case AlbumSort::RecentlyAdded:
        if (a.added_unix != b.added_unix) return a.added_unix > b.added_unix;
        return by_title();
      case AlbumSort::MostPlayed:
        if (a.plays != b.plays) return a.plays > b.plays;
        return by_title();
      case AlbumSort::MostTracks:
        if (a.track_count != b.track_count) return a.track_count > b.track_count;
        return by_title();
    }
    return false;
  });
}

void sort_genres(std::vector<db::GenreCount>& v, GenreSort s) {
  std::stable_sort(v.begin(), v.end(), [s](const db::GenreCount& a, const db::GenreCount& b) {
    bool decided = false;
    const bool unknown = empty_last(a.name, b.name, decided);
    if (decided) return unknown;
    switch (s) {
      case GenreSort::Biggest:
        if (a.track_count != b.track_count) return a.track_count > b.track_count;
        return compare(a.name, b.name) < 0;
      case GenreSort::NameAsc: return compare(a.name, b.name) < 0;
      case GenreSort::NameDesc: return compare(a.name, b.name) > 0;
    }
    return false;
  });
}

void sort_playlists(std::vector<Playlist>& v, PlaylistSort s) {
  std::stable_sort(v.begin(), v.end(), [s](const Playlist& a, const Playlist& b) {
    switch (s) {
      case PlaylistSort::NameAsc: return compare(a.name, b.name) < 0;
      case PlaylistSort::NameDesc: return compare(a.name, b.name) > 0;
      case PlaylistSort::Newest: return a.id.value > b.id.value;
    }
    return false;
  });
}

}  // namespace bh::ui
