find_package(Qt6 REQUIRED COMPONENTS Widgets Network)
if(UNIX AND NOT APPLE)
  find_package(Qt6 REQUIRED COMPONENTS DBus)
endif()

add_library(bh_ui STATIC
  album_tracks_view.cpp
  app_services.cpp
  controls.cpp
  cover_cache.cpp
  cover_picker.cpp
  equalizer_dialog.cpp
  folder_watcher.cpp
  genres_view.cpp
  personalize_dialog.cpp
  playlists_view.cpp
  glyphs.cpp
  home_view.cpp
  library_dialog.cpp
  library_service.cpp
  library_sort.cpp
  lastfm_dialog.cpp
  lastfm_scrobbler.cpp
  lyrics_service.cpp
  online_cover_service.cpp
  main_window.cpp
  main_window_extras.cpp
  mini_player.cpp
  nav_tree.cpp
  now_playing_panel.cpp
  now_playing_stage.cpp
  spectrum.cpp
  playback_bridge.cpp
  queue_model.cpp
  quick_launcher.cpp
  smart_playlist_dialog.cpp
  stats_dialog.cpp
  tag_editor.cpp
  theme.cpp
  tile_grid.cpp
  track_cache.cpp
  track_delegate.cpp
  track_table_model.cpp
  transport_bar.cpp
  updater.cpp
  view_selector.cpp
)
if(UNIX AND NOT APPLE)
  target_sources(bh_ui PRIVATE mpris_bridge.cpp)
  target_link_libraries(bh_ui PUBLIC Qt6::DBus)
  target_compile_definitions(bh_ui PUBLIC BH_HAS_MPRIS=1)
endif()
add_library(bh::ui ALIAS bh_ui)
set_target_properties(bh_ui PROPERTIES AUTOMOC ON)
target_include_directories(bh_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(bh_ui PUBLIC bh::playback Qt6::Widgets Qt6::Network PRIVATE bh_warnings)

# Manrope (SIL Open Font License, see fonts/Manrope-OFL.txt) for the now playing lyrics.
qt_add_resources(bh_ui bh_ui_fonts PREFIX "/fonts" BASE fonts FILES fonts/Manrope.ttf)
# The Last.fm wordmark (from Wikimedia Commons, File:Lastfm logo.svg), pre-rendered so Qt SVG
# isn't needed. Last.fm's trademark; shown only to identify the Last.fm connection.
qt_add_resources(bh_ui bh_ui_images PREFIX "/images" BASE images FILES images/lastfm-logo.png images/chevron.png)

# BeatHive's Last.fm API account. Desktop clients have to ship the key and shared secret, so they
# are baked in at build time and kept out of the repository: pass -DBH_LASTFM_API_KEY=... or set
# the environment variables of the same name when configuring. Without them Last.fm is disabled.
set(BH_LASTFM_API_KEY "" CACHE STRING "Last.fm API key")
set(BH_LASTFM_API_SECRET "" CACHE STRING "Last.fm shared secret")
foreach(var BH_LASTFM_API_KEY BH_LASTFM_API_SECRET)
  if(NOT ${var} AND DEFINED ENV{${var}})
    set(${var} "$ENV{${var}}" CACHE STRING "" FORCE)
  endif()
endforeach()
if(NOT BH_LASTFM_API_KEY OR NOT BH_LASTFM_API_SECRET)
  message(STATUS "Last.fm API key not set; Last.fm scrobbling will be unavailable in this build")
endif()
set_property(SOURCE lastfm_scrobbler.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  "BH_LASTFM_API_KEY=\"${BH_LASTFM_API_KEY}\"" "BH_LASTFM_API_SECRET=\"${BH_LASTFM_API_SECRET}\"")

# The release version ("0.1.27"), for the About box and the updater. CI tags set GITHUB_REF_NAME
# ("v0.1.27"); local builds leave it empty and never update themselves.
set(BH_APP_VERSION "" CACHE STRING "BeatHive release version (empty for development builds)")
if(NOT BH_APP_VERSION AND "$ENV{GITHUB_REF_NAME}" MATCHES "^v([0-9]+\\.[0-9]+\\.[0-9]+)$")
  set(BH_APP_VERSION "${CMAKE_MATCH_1}")
endif()
set_property(SOURCE updater.cpp APPEND PROPERTY COMPILE_DEFINITIONS "BH_APP_VERSION=\"${BH_APP_VERSION}\"")
