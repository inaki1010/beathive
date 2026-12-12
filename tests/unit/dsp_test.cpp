#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>
#include <vector>

#include "core/playback/dsp.hpp"

using namespace bh;
using namespace bh::playback;
using Catch::Approx;

TEST_CASE("replay gain factor follows mode, falls back, and prevents clipping") {
  ReplayGain rg;
  CHECK(replay_gain_factor(rg, ReplayGainMode::Track, 0, true) == 1.0f);  // untagged: unchanged

  rg.track_gain_db = -6.0;
  rg.album_gain_db = -3.0;
  CHECK(replay_gain_factor(rg, ReplayGainMode::Off, 0, true) == 1.0f);
  CHECK(replay_gain_factor(rg, ReplayGainMode::Track, 0, true) == Approx(std::pow(10.0, -6.0 / 20)).epsilon(1e-4));
  CHECK(replay_gain_factor(rg, ReplayGainMode::Album, 0, true) == Approx(std::pow(10.0, -3.0 / 20)).epsilon(1e-4));
  CHECK(replay_gain_factor(rg, ReplayGainMode::Track, 6, true) == Approx(1.0).epsilon(1e-4));  // pre-amp

  ReplayGain only_track;
  only_track.track_gain_db = -6.0;
  CHECK(replay_gain_factor(only_track, ReplayGainMode::Album, 0, false) ==
        replay_gain_factor(only_track, ReplayGainMode::Track, 0, false));

  ReplayGain loud;
  loud.track_gain_db = 6.0;
  loud.track_peak = 0.8;
  CHECK(replay_gain_factor(loud, ReplayGainMode::Track, 0, true) == Approx(1.25f));
  CHECK(replay_gain_factor(loud, ReplayGainMode::Track, 0, false) == Approx(std::pow(10.0, 6.0 / 20)).epsilon(1e-4));
}

namespace {
// Peak amplitude of a sine at `freq` after the equalizer has settled.
float response(Equalizer& eq, float freq, int rate = 48000) {
  eq.reset();
  std::vector<float> x(static_cast<std::size_t>(rate) / 2 * 2);  // 0.5 s, stereo
  const std::size_t frames = x.size() / 2;
  for (std::size_t i = 0; i < frames; ++i)
    x[2 * i] = x[2 * i + 1] = 0.1f * static_cast<float>(std::sin(2 * std::numbers::pi * freq * static_cast<double>(i) / rate));
  eq.process(x.data(), frames, 2);
  float peak = 0;
  for (std::size_t i = frames / 2; i < frames; ++i) peak = std::max(peak, std::abs(x[2 * i]));
  return peak / 0.1f;
}
}  // namespace

TEST_CASE("equalizer is transparent when flat and boosts or cuts its band") {
  Equalizer eq;
  std::array<float, Equalizer::kBands> gains{};
  eq.configure(gains, 0, 48000);
  for (std::size_t b = 0; b < Equalizer::kBands; ++b) CHECK_FALSE(eq.band_active(b));
  CHECK(response(eq, 1000) == Approx(1.0f).epsilon(0.01));

  gains[5] = 12;  // 1 kHz
  eq.configure(gains, 0, 48000);
  CHECK(response(eq, 1000) == Approx(std::pow(10.0, 12.0 / 20)).epsilon(0.03));
  CHECK(response(eq, 60) == Approx(1.0f).epsilon(0.05));  // far from the band: untouched

  gains[5] = -12;
  eq.configure(gains, 0, 48000);
  CHECK(response(eq, 1000) == Approx(std::pow(10.0, -12.0 / 20)).epsilon(0.03));

  gains = {};
  eq.configure(gains, -6, 48000);  // pre-amp alone
  CHECK(response(eq, 1000) == Approx(std::pow(10.0, -6.0 / 20)).epsilon(0.01));

  gains[9] = 12;  // 16 kHz is past 0.45 * Nyquist-limited range at 32 kHz
  eq.configure(gains, 0, 32000);
  CHECK_FALSE(eq.band_active(9));
}
