#pragma once
#include <QString>
#include <vector>

#include "core/db/query.hpp"
#include "core/model/playlist.hpp"
#include "core/model/track.hpp"

namespace bh::ui {

// How the browse views order things (View ▸ Sort). Values are saved in the settings.
enum class ArtistSort { NameAsc, NameDesc, MostTracks, MostAlbums };
enum class AlbumSort { ArtistTitle, ArtistYear, TitleAsc, TitleDesc, Newest, Oldest, RecentlyAdded, MostPlayed, MostTracks };
enum class GenreSort { Biggest, NameAsc, NameDesc };
enum class PlaylistSort { NameAsc, NameDesc, Newest };

// Names compare case-insensitively with numbers in numeric order ("Vol. 2" before "Vol. 10").
void sort_artists(std::vector<ArtistSummary>& v, ArtistSort s);
void sort_albums(std::vector<AlbumSummary>& v, AlbumSort s);
void sort_genres(std::vector<db::GenreCount>& v, GenreSort s);
void sort_playlists(std::vector<Playlist>& v, PlaylistSort s);

}  // namespace bh::ui
