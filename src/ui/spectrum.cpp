#include "ui/spectrum.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bh::ui {

namespace {

constexpr float kMinHz = 35.0f;
constexpr float kMaxHz = 16000.0f;
constexpr float kFloorDb = -64.0f;  // maps to an empty bar
constexpr float kCeilDb = -8.0f;    // maps to a full bar
constexpr float kTiltDbPerOctave = 3.0f;  // music falls off toward the treble; lift it so bars stay lively

// In-place iterative radix-2 FFT; data.size() must be a power of two.
void fft(std::vector<std::complex<float>>& data) {
  const std::size_t n = data.size();
  for (std::size_t i = 1, j = 0; i < n; ++i) {
    std::size_t bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(data[i], data[j]);
  }
  for (std::size_t len = 2; len <= n; len <<= 1) {
    const float angle = -2.0f * std::numbers::pi_v<float> / static_cast<float>(len);
    const std::complex<float> step(std::cos(angle), std::sin(angle));
    for (std::size_t i = 0; i < n; i += len) {
      std::complex<float> w(1.0f, 0.0f);
      for (std::size_t k = 0; k < len / 2; ++k) {
        const auto even = data[i + k];
        const auto odd = data[i + k + len / 2] * w;
        data[i + k] = even + odd;
        data[i + k + len / 2] = even - odd;
        w *= step;
      }
    }
  }
}

}  // namespace

SpectrumAnalyzer::SpectrumAnalyzer() : window_(kFftSize), fft_(kFftSize), magnitudes_(kFftSize / 2) {
  for (std::size_t i = 0; i < kFftSize; ++i)
    window_[i] = 0.5f - 0.5f * std::cos(2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(kFftSize - 1));
}

void SpectrumAnalyzer::reset() {
  std::fill(levels_.begin(), levels_.end(), 0.0f);
  std::fill(peaks_.begin(), peaks_.end(), 0.0f);
  std::fill(peak_hold_.begin(), peak_hold_.end(), 0.0f);
  bass_ = 0.0f;
}

void SpectrumAnalyzer::update(std::span<const float> samples, int sample_rate, std::size_t bands, float dt) {
  if (levels_.size() != bands) {
    levels_.assign(bands, 0.0f);
    peaks_.assign(bands, 0.0f);
    peak_hold_.assign(bands, 0.0f);
  }
  dt = std::clamp(dt, 0.0f, 0.1f);
  const bool silent = samples.size() < kFftSize || sample_rate <= 0;

  if (!silent) {
    const auto newest = samples.last(kFftSize);
    for (std::size_t i = 0; i < kFftSize; ++i) fft_[i] = {newest[i] * window_[i], 0.0f};
    fft(fft_);
    // A full-scale sine peaks at N/4 with a Hann window; scale so that reads as 1.0 (0 dB).
    const float scale = 4.0f / static_cast<float>(kFftSize);
    for (std::size_t i = 0; i < magnitudes_.size(); ++i) magnitudes_[i] = std::abs(fft_[i]) * scale;
  }

  const float hz_per_bin = silent ? 1.0f : static_cast<float>(sample_rate) / static_cast<float>(kFftSize);
  const float max_hz = silent ? kMaxHz : std::min(kMaxHz, static_cast<float>(sample_rate) * 0.5f);
  const float ratio = max_hz / kMinHz;
  const float attack = 1.0f - std::exp(-dt * 35.0f);
  float bass_sum = 0.0f;
  int bass_count = 0;

  for (std::size_t b = 0; b < bands; ++b) {
    const float lo = kMinHz * std::pow(ratio, static_cast<float>(b) / static_cast<float>(bands));
    const float hi = kMinHz * std::pow(ratio, static_cast<float>(b + 1) / static_cast<float>(bands));
    const float center = std::sqrt(lo * hi);
    float target = 0.0f;
    if (!silent) {
      const auto first = static_cast<std::size_t>(std::ceil(lo / hz_per_bin));
      const auto last = std::min(magnitudes_.size() - 1, static_cast<std::size_t>(std::floor(hi / hz_per_bin)));
      float mag = 0.0f;
      if (first <= last) {
        for (std::size_t i = first; i <= last; ++i) mag = std::max(mag, magnitudes_[i]);
      } else {  // narrower than a bin (the low end): interpolate at the band's center
        const float pos = std::min(center / hz_per_bin, static_cast<float>(magnitudes_.size() - 2));
        const auto i = static_cast<std::size_t>(pos);
        const float f = pos - static_cast<float>(i);
        mag = magnitudes_[i] * (1.0f - f) + magnitudes_[i + 1] * f;
      }
      const float db = 20.0f * std::log10(std::max(mag, 1e-7f)) + kTiltDbPerOctave * std::log2(center / 1000.0f);
      target = std::clamp((db - kFloorDb) / (kCeilDb - kFloorDb), 0.0f, 1.0f);
    }
    if (center < 160.0f) {
      bass_sum += target;
      ++bass_count;
    }

    float& level = levels_[b];
    if (target > level) level += (target - level) * attack;           // snap up quickly
    else level = std::max(target, level - dt * (0.9f + level * 1.6f));  // fall smoothly, faster from high up

    float& peak = peaks_[b];
    float& hold = peak_hold_[b];
    if (level >= peak) {
      peak = level;
      hold = 0.35f;
    } else if (hold > 0.0f) {
      hold -= dt;
    } else {
      peak = std::max(level, peak - dt * 0.55f);
    }
  }

  const float bass_target = bass_count ? bass_sum / static_cast<float>(bass_count) : 0.0f;
  const float k = bass_target > bass_ ? 1.0f - std::exp(-dt * 25.0f) : 1.0f - std::exp(-dt * 5.0f);
  bass_ += (bass_target - bass_) * k;
}

}  // namespace bh::ui
