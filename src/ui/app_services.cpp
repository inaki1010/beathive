#include "ui/app_services.hpp"

#include <functional>

#include "core/db/track_repo.hpp"
#include "core/playback/dsp.hpp"

namespace bh::ui {

AppServices::AppServices(std::filesystem::path dir, db::Database ui_db, db::Database pb_db,
                         std::unique_ptr<playback::IAudioOutput> out)
    : data_dir(std::move(dir)),
      db_path(data_dir / "library.db"),
      db(std::move(ui_db)),
      playback_db(std::move(pb_db)),
      engine(std::move(out)),
      controller(engine, [this](TrackId id) -> std::optional<std::filesystem::path> {
        auto t = db::TrackRepo(playback_db).get(id);
        if (!t || !*t || (*t)->file.missing) return std::nullopt;
        return (*t)->file.path;
      }) {
  // Runs under the controller's lock, which is what guards playback_db.
  controller.set_gain_resolver([this](TrackId id) {
    const auto mode = replay_gain.load();
    if (mode == ReplayGainMode::Off) return 1.0f;
    auto t = db::TrackRepo(playback_db).get(id);
    if (!t || !*t) return 1.0f;
    return playback::replay_gain_factor((*t)->tags.replay_gain, mode, replay_gain_preamp_db.load(),
                                        prevent_clipping.load());
  });
  controller.set_group_resolver([this](TrackId id) -> std::uint64_t {
    auto t = db::TrackRepo(playback_db).get(id);
    if (!t || !*t || (*t)->tags.album.empty()) return 0;
    const AlbumKey key = album_key_of(**t);
    return std::hash<std::string>{}(key.album_artist + '\x1f' + key.album) | 1;  // never 0
  });
}

Result<std::unique_ptr<AppServices>> AppServices::create(const std::filesystem::path& data_dir, bool null_audio) {
  std::error_code ec;
  std::filesystem::create_directories(data_dir, ec);
  if (ec) return std::unexpected(Error{ErrorCode::Io, "cannot create " + data_dir.string() + ": " + ec.message()});

  auto path = data_dir / "library.db";
  auto ui = db::Database::open(path);
  BH_TRY(ui);
  auto pb = db::Database::open(path);
  BH_TRY(pb);
  return std::unique_ptr<AppServices>(
      new AppServices(data_dir, std::move(*ui), std::move(*pb), playback::make_miniaudio_output(null_audio)));
}

}  // namespace bh::ui
