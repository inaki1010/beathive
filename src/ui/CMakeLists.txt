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
  filter_browser.cpp
  genres_view.cpp
  personalize_dialog.cpp
  glyphs.cpp
  library_dialog.cpp
  library_service.cpp
  lastfm_scrobbler.cpp
  lyrics_service.cpp
  main_window.cpp
  nav_tree.cpp
  now_playing_panel.cpp
  now_playing_stage.cpp
  spectrum.cpp
  playback_bridge.cpp
  queue_model.cpp
  theme.cpp
  tile_grid.cpp
  track_cache.cpp
  track_delegate.cpp
  track_table_model.cpp
  transport_bar.cpp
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
