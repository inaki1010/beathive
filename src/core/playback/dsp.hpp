#pragma once
#include <array>
#include <cstddef>

#include "core/model/settings.hpp"
#include "core/model/track.hpp"

namespace bh::playback {

// Linear gain for a track under the given ReplayGain mode. Album mode falls back to the track
// values (and vice versa); untagged tracks play unchanged. With `prevent_clipping` the gain is
// lowered so the tagged peak stays at or below full scale.
float replay_gain_factor(const ReplayGain& rg, ReplayGainMode mode, float preamp_db, bool prevent_clipping);

// 10-band graphic equalizer (peaking biquads, one octave apart from 31 Hz to 16 kHz) plus a
// pre-amp. Real-time safe: no allocation, no locks.
class Equalizer {
 public:
  static constexpr std::size_t kBands = EqualizerSettings::kBands;
  static constexpr std::size_t kMaxChannels = 8;
  static constexpr std::array<float, kBands> kFrequencies{31.25f, 62.5f, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

  // Gains are clamped to [-12, +12] dB. Filter state is kept, so changes while playing are smooth.
  void configure(const std::array<float, kBands>& gains_db, float preamp_db, int sample_rate);
  void reset();  // clears filter state (new stream / format)
  void process(float* interleaved, std::size_t frames, std::size_t channels);

  struct Coeffs {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  };
  const Coeffs& coeffs(std::size_t band) const { return coeffs_[band]; }
  bool band_active(std::size_t band) const { return active_[band]; }

 private:
  std::array<Coeffs, kBands> coeffs_{};
  std::array<bool, kBands> active_{};
  float preamp_ = 1.0f;
  struct State {
    float z1 = 0, z2 = 0;
  };
  std::array<std::array<State, kBands>, kMaxChannels> state_{};
};

// Built-in presets (name, gains); the first is "Flat".
struct EqPreset {
  const char* name;
  std::array<float, Equalizer::kBands> gains;
};
extern const std::array<EqPreset, 10> kEqPresets;

}  // namespace bh::playback
