#pragma once
#include <array>
#include <string>
#include <vector>

#include "core/db/sqlite.hpp"
#include "core/model/track.hpp"

namespace bh::db {

// What was listened to over a period.
//
// Plays from before the play history existed were counted per song but not dated (except the
// latest). A song can't have been played before it was added, so when it was added within the
// period its whole play count belongs there; those plays are in the totals and the top lists, but
// not in `days` and `by_hour`.
struct ListeningStats {
  struct Top {
    std::string name;
    std::string detail;  // the artist, for songs and albums
    int plays = 0;
    std::chrono::milliseconds time{0};
    ArtId art;
    TrackId track;  // the song itself, or the most played song of the artist / album
  };
  struct Day {
    std::string date;  // YYYY-MM-DD, local time
    int plays = 0;
    std::chrono::milliseconds time{0};
  };
  int plays = 0;
  int undated = 0;  // how many of those plays have no known date
  std::chrono::milliseconds time{0};  // full length of every counted play
  int songs = 0, artists = 0, albums = 0;  // distinct
  int first_plays = 0;                     // songs heard for the first time in the period
  int streak_days = 0;                     // days in a row with music, up to today or yesterday
  std::array<int, 24> by_hour{};           // plays per hour of the day, local time
  std::vector<Day> days;                   // only days with plays, oldest first
  std::vector<Top> top_songs, top_artists, top_albums;
};

// Plays with from <= time < to.
Result<ListeningStats> listening_stats(Database& db, Timestamp from, Timestamp to, int top = 10);

}  // namespace bh::db
