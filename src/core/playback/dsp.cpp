#include "core/playback/dsp.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bh::playback {

namespace {
float db_to_linear(double db) { return static_cast<float>(std::pow(10.0, db / 20.0)); }
}  // namespace

float replay_gain_factor(const ReplayGain& rg, ReplayGainMode mode, float preamp_db, bool prevent_clipping) {
  if (mode == ReplayGainMode::Off) return 1.0f;
  const bool album = mode == ReplayGainMode::Album;
  const auto gain = album ? (rg.album_gain_db ? rg.album_gain_db : rg.track_gain_db)
                          : (rg.track_gain_db ? rg.track_gain_db : rg.album_gain_db);
  if (!gain) return 1.0f;
  const auto peak = album ? (rg.album_peak ? rg.album_peak : rg.track_peak)
                          : (rg.track_peak ? rg.track_peak : rg.album_peak);
  float factor = db_to_linear(*gain + preamp_db);
  if (prevent_clipping && peak && *peak > 0.0) factor = std::min(factor, static_cast<float>(1.0 / *peak));
  return std::clamp(factor, 0.0f, 8.0f);
}

void Equalizer::configure(const std::array<float, kBands>& gains_db, float preamp_db, int sample_rate) {
  preamp_ = db_to_linear(std::clamp(preamp_db, -12.0f, 12.0f));
  constexpr double q = std::numbers::sqrt2;  // about one octave wide
  for (std::size_t b = 0; b < kBands; ++b) {
    const double g = std::clamp(gains_db[b], -12.0f, 12.0f);
    // Skip flat bands and bands too close to Nyquist to shape anything meaningful.
    active_[b] = std::abs(g) > 0.01 && sample_rate > 0 && kFrequencies[b] < 0.45 * sample_rate;
    if (!active_[b]) {
      coeffs_[b] = {};
      for (auto& ch : state_) ch[b] = {};  // start clean if the band comes back
      continue;
    }
    // RBJ audio EQ cookbook peaking filter.
    const double a = std::pow(10.0, g / 40.0);
    const double w0 = 2.0 * std::numbers::pi * kFrequencies[b] / sample_rate;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double cw = std::cos(w0);
    const double a0 = 1.0 + alpha / a;
    coeffs_[b] = {static_cast<float>((1.0 + alpha * a) / a0), static_cast<float>(-2.0 * cw / a0),
                  static_cast<float>((1.0 - alpha * a) / a0), static_cast<float>(-2.0 * cw / a0),
                  static_cast<float>((1.0 - alpha / a) / a0)};
  }
}

void Equalizer::reset() { state_ = {}; }

void Equalizer::process(float* x, std::size_t frames, std::size_t channels) {
  channels = std::min(channels, kMaxChannels);
  for (std::size_t c = 0; c < channels; ++c) {
    auto& st = state_[c];
    for (std::size_t i = 0; i < frames; ++i) {
      float v = x[i * channels + c] * preamp_;
      for (std::size_t b = 0; b < kBands; ++b) {
        if (!active_[b]) continue;
        const auto& k = coeffs_[b];
        auto& s = st[b];
        // Transposed direct form II.
        const float y = k.b0 * v + s.z1;
        s.z1 = k.b1 * v - k.a1 * y + s.z2;
        s.z2 = k.b2 * v - k.a2 * y;
        v = y;
      }
      x[i * channels + c] = v;
    }
  }
}

const std::array<EqPreset, 10> kEqPresets{{
    {"Flat", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {"Bass Boost", {6, 5, 4, 2, 0, 0, 0, 0, 0, 0}},
    {"Bass Cut", {-6, -5, -3, -1, 0, 0, 0, 0, 0, 0}},
    {"Treble Boost", {0, 0, 0, 0, 0, 1, 2, 4, 5, 6}},
    {"Vocal", {-2, -2, -1, 1, 3, 3, 2, 1, 0, -1}},
    {"Rock", {4, 3, 2, 0, -1, -1, 1, 2, 3, 4}},
    {"Pop", {-1, 1, 2, 3, 2, 0, -1, -1, 1, 2}},
    {"Jazz", {3, 2, 1, 2, -1, -1, 0, 1, 2, 3}},
    {"Classical", {4, 3, 2, 1, -1, -1, 0, 2, 3, 4}},
    {"Electronic", {5, 4, 1, 0, -2, 1, 0, 1, 4, 5}},
}};

}  // namespace bh::playback
