#pragma once

#include <complex>
#include <cstddef>
#include <span>
#include <vector>

namespace bh::ui {

// Turns the newest audio samples into smoothed, log-spaced frequency band levels for a
// visualizer. Levels and peaks are 0..1, lowest frequency first.
class SpectrumAnalyzer {
 public:
  static constexpr std::size_t kFftSize = 2048;

  SpectrumAnalyzer();

  // `samples` is the newest mono audio (at least kFftSize values are used, the latest ones);
  // empty means silence, which lets the bars fall back down. `dt` is the seconds since the last call.
  void update(std::span<const float> samples, int sample_rate, std::size_t bands, float dt);
  void reset();

  const std::vector<float>& levels() const { return levels_; }
  const std::vector<float>& peaks() const { return peaks_; }
  float bass() const { return bass_; }  // smoothed low-end energy, 0..1

 private:
  std::vector<float> window_;
  std::vector<std::complex<float>> fft_;
  std::vector<float> magnitudes_;
  std::vector<float> levels_, peaks_, peak_hold_;
  float bass_ = 0.0f;
};

}  // namespace bh::ui
