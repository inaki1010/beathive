# BeatHive

A music library manager and player for Linux and Windows, written in C++23 with Qt 6. Built for large local collections, inspired by MusicBee.

![BeatHive, dark theme, Home](docs/screenshot-home-dark.png)

Status: early development (v0.1.x). [SPEC.md](SPEC.md) has the roadmap.

## Features

### Library
- Add folders under **File ▸ Library Folders…** (Ctrl+O). Scanning is multi-threaded and incremental; F5 rescans.
- Live folder watching (**File ▸ Watch Folders for Changes**, on by default): music you add, rename or delete shows up by itself. Tags edited in place by another program still need F5.
- **File ▸ Remove Missing Songs…** clears out songs whose files are gone.
- Reads tags from MP3, FLAC, Ogg Vorbis, Opus, M4A and more (TagLib).
- Play counts, star ratings and hearts (click them in any track list), Recently Added and Recently Played. Hearts are sent to Last.fm as loved tracks when connected.

### Views
**Home** (Ctrl+0): one-click mixes (hearts, rediscover, never played, your biggest genres) and shelves of albums: recently played, on repeat, new, forgotten favourites, and a daily handful you've hardly touched.

Then Ctrl+1 to Ctrl+6:

1. **Tracks**: sortable, reorderable columns, including Time.
2. **Album & Tracks**: albums with their track lists.
3. **Album Covers**: cover grid. Optional compact mode (hairline gaps, covers fill the width) and titles under covers (shown on hover when off).
4. **Genres**: a tile per genre, made from its biggest albums. Opens a genre page with Play, Shuffle and its albums.
5. **Playlists**: your playlists as tiles. Open one to see and edit its songs.
6. **Now Playing**: see below.

An artist sidebar narrows any view. Ctrl+F searches the whole library. **Ctrl+K** jumps straight to any song, album, artist, playlist or menu command.

**View ▸ Mini Player** (Ctrl+M) shrinks BeatHive to a small always-on-top window (Wayland compositors may not honour always-on-top).

### Listening stats
**Tools ▸ Listening Stats…** (Ctrl+I): listening time, plays, streak, plays per day and per hour, and your top songs, artists and albums over 7 days, 30 days, a year or all time. Kept on your computer. Plays from before this feature were counted but not dated: they are included in the totals and top lists of any period the song was added in, but not in the charts.

![Listening stats](docs/screenshot-stats-dark.png)

**View ▸ Sort** orders artists (name A–Z or Z–A, most songs, most albums), albums (by artist then title or then oldest first, title, release date, recently added, most played, most songs), genres and playlists.

### Playlists
- The **Playlists** tab lists them. Create one with **New Playlist** there, or right-click songs ▸ **Add to Playlist ▸ New Playlist…**.
- Add songs with right-click ▸ **Add to Playlist**, or drag them onto a playlist in the sidebar (turn the sidebar list on in **Personalize**).
- **Smart playlists** fill themselves from rules (artist, genre, year, hearts, rating, times played, last played, date added, length…), with an order and an optional limit. Start from a template or from scratch; the match count updates as you edit. Right-click ▸ **Edit Rules…** to change one.
- Drag rows to reorder them. Delete (or right-click ▸ **Remove from Playlist**) removes songs from the playlist, not from your library.
- Right-click a playlist (or **More…** on its page) to play, shuffle, rename, delete or export it as M3U. **Import M3U…** is on the Playlists tab.

### Playback
- Gapless, FFmpeg decoding, miniaudio output. Optional crossfade of 2 to 12 seconds (**Playback ▸ Crossfade**); songs of one album stay gapless.
- Pick the output device under **Playback ▸ Output Device**. If it is unplugged, the system default is used.
- The queue, the song and the position are remembered between sessions.
- **Start Radio** (right-click a song) plays songs like it. **Playback ▸ Keep Playing Similar Songs** does the same whenever the queue runs out.
- **Playback ▸ Sleep Timer** fades out and pauses after a while, or stops after the current song.
- Queue: right-click songs, albums, genres or playlists ▸ **Queue Next** or **Add to Queue**. Drag songs in the Up Next panel to reorder them; right-click there to play one, move it next, or remove it.
- Shuffle reorders the queue itself, so Up Next always shows what really plays next. Turning it off restores the original order.
- 10-band equalizer (**Playback ▸ Equalizer…**, Ctrl+E): drag points on a curve drawn over the live spectrum of what's playing. Presets and pre-amp; changes are heard immediately.
- Optional ReplayGain (**Playback ▸ ReplayGain**): Off, Track or Album, using the files' ReplayGain tags, with clipping prevention. Off by default.
- Linux media keys and desktop controls via MPRIS.
- Optional Last.fm scrobbling.

### Now Playing
- Blurred cover background, live spectrum, and timed lyrics that scroll with the song. Click a line to seek to it.
- Layouts: lyrics only, cover and lyrics (large cover, title and artist beside the lyrics), or cover only.
- Fullscreen with optional seek bar and transport controls; Space plays/pauses.

### Lyrics
- `.lrc` files next to a song load automatically.
- **Find Lyrics Online** (Now Playing, or right-click a track/album/selection) searches [LRCLIB](https://lrclib.net) and saves a `.lrc` beside the song, or in the app cache if that folder is read-only. Bulk lookups show progress in the status bar.
- **Remove Lyric File** moves the `.lrc` to the trash.
- Only the title, artist, album and duration are sent, and only when you ask.

### Cover art
- Uses embedded art or an image in the folder (`cover.jpg`, `Folder.jpg`, `Front.png`, `Album - Title.jpg`, and the parent folder for `CD1`/`CD2` layouts).
- **Choose Album Cover… / Choose Song Cover…** (right-click) shows every candidate: scanned covers, every image in the music's folders, and images you add. Your pick survives rescans, a song's pick overrides its album's, and **Use Original** reverts. Music files are not modified.
- **Find Album Cover Online…** (right-click an album) looks the album up on MusicBrainz, downloads its front cover from the Cover Art Archive, and shows it. Then either **Embed in Songs** (written into the music files) or **Add as Option** (kept as one of the album's cover choices). Only the album title and artist are sent, and only when you ask.

### Editing
- **Edit song/album metadata…** (right-click): title, artists, album artist, composer, genre, year, track and disc numbers, comment, artwork. Writes to the files. With several songs selected, only the fields you change are written and each song keeps the rest.
- **Tools ▸ Undo Metadata Edit** (Ctrl+Z) puts back the tags and front cover from before the last edit, until BeatHive is closed.
- **Tools ▸ Fix Featured Artists…** turns `Artist ft. Guest` into separate artist entries and sets the album artist to the main artist, so guests stop appearing as their own artists and albums stay together. Every change is previewed before it is written.

### Personalize
**View ▸ Personalize…** (Ctrl+,): dark/light theme, accent colour (presets or any custom colour), cover size, compact grid, titles under covers, Library shortcuts and playlists in the sidebar, hiding artists who only feature on other people's albums, and Now Playing layout and fullscreen controls. Changes apply live.

![BeatHive, light theme, Album & Tracks view](docs/screenshot-albums-light.png)

## Install

Prebuilt packages are on the [Releases](../../releases) page:

- **Arch Linux**: `beathive-<version>-x86_64.pkg.tar.zst`
  ```sh
  sudo pacman -U beathive-<version>-x86_64.pkg.tar.zst
  ```
  Installs dependencies and adds BeatHive to the app menu.
- **Windows**: `beathive-<version>-windows-x64.zip`. Unzip and run `beathive.exe`.

Installed packages update themselves: BeatHive checks for a new release at startup and every few hours, downloads it in the background, and offers **Restart to update** in the status bar. On Arch Linux BeatHive asks for your password and installs it with sudo. Turn it off, or check by hand, under **Help**.

Pushing a `v*` tag builds and publishes both through GitHub Actions.

## Build

Requires CMake ≥ 3.25, Ninja, a C++23 compiler (GCC 13+, Clang 17+ or MSVC 2022), Qt 6 (Widgets, SVG), FFmpeg, TagLib 2 and SQLite. Catch2, nlohmann-json and miniaudio are fetched automatically.

```sh
# Arch Linux
sudo pacman -S cmake ninja qt6-base qt6-svg ffmpeg taglib sqlite

cmake --preset release
cmake --build --preset release
./build/release/src/app/beathive
```

To build with Last.fm support, pass your own API account when configuring: `-DBH_LASTFM_API_KEY=… -DBH_LASTFM_API_SECRET=…` (or set environment variables with the same names). Without them, Last.fm is unavailable in that build.

## Last.fm scrobbling

Open **Tools ▸ Last.fm…**, click **Connect Last.fm account** and approve BeatHive in your browser. The window updates as soon as you approve, and scrobbling turns on.

In the same window you can choose when a song is scrobbled (after a percentage of it, after some minutes of listening, or whichever comes first; never earlier than Last.fm allows), and whether hearts are sent to Last.fm as loved tracks. Tracks under 30 seconds are never scrobbled.

## Keyboard shortcuts

| Key | Action |
|---|---|
| Ctrl+Space | Play / pause |
| Ctrl+. | Stop |
| Ctrl+→ / Ctrl+← | Next / previous |
| Ctrl+↑ / Ctrl+↓ | Volume up / down |
| Ctrl+Shift+→ / Ctrl+Shift+← | Skip 10 seconds forward / back |
| Ctrl+K | Quick jump |
| Ctrl+I | Listening stats |
| Ctrl+M | Mini player |
| Ctrl+Z | Undo the last metadata edit |
| Ctrl+0 | Home |
| Ctrl+1 … Ctrl+6 | Tracks, Album & Tracks, Album Covers, Genres, Playlists, Now Playing |
| Ctrl+F | Search |
| Ctrl+O | Library folders |
| Ctrl+E | Equalizer |
| F5 | Rescan |
| F8 | Now Playing panel |
| Ctrl+, | Personalize |
| Delete | Remove from queue (queue focused) |
| Backspace | Back from a genre page |

## Tests

```sh
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
```

About 150 unit and UI tests, including audio continuity checks and a threaded playback stress run. UI tests run headless (`QT_QPA_PLATFORM=offscreen`).

## Project layout

| Path | Contents |
|---|---|
| `src/core` | UI-independent code: data model, SQLite, tag I/O, scanner, playback engine |
| `src/ui` | Qt widgets and models |
| `src/app` | The `beathive` executable |
| `tools/` | `bh_scan` (index a folder from the terminal), `bh_play` (gapless CLI player) |
| `tests/` | Unit and UI tests; small audio fixtures in `tests/data` |
| `packaging/` | Arch PKGBUILD, desktop entry, icon |

## Developer options

```sh
beathive --data-dir DIR --add-folder MUSIC --null-audio   # throwaway library, no audio output
beathive ... --screenshot out.png [--autoplay-row N]       # render the window to a PNG and exit
```

The library database and settings live in `~/.local/share/beathive/` on Linux, outside the repo.

## Credits

Lyrics are set in [Manrope](https://github.com/googlefonts/manrope), bundled under the SIL Open Font License (`src/ui/fonts/Manrope-OFL.txt`).
