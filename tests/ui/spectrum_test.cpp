#include <QImage>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <numbers>
#include <vector>

#include "ui/now_playing_stage.hpp"
#include "ui/spectrum.hpp"

using namespace bh::ui;

namespace {
std::vector<float> sine(float hz, int rate, float amplitude = 0.5f) {
  std::vector<float> out(SpectrumAnalyzer::kFftSize);
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = amplitude * std::sin(2.0f * std::numbers::pi_v<float> * hz * static_cast<float>(i) / static_cast<float>(rate));
  return out;
}
}  // namespace

TEST_CASE("spectrum: a tone lights up the band holding its frequency, and silence lets it fall") {
  SpectrumAnalyzer s;
  const auto tone = sine(1000.0f, 48000);
  for (int i = 0; i < 20; ++i) s.update(tone, 48000, 32, 1.0f / 60);
  const auto& levels = s.levels();
  REQUIRE(levels.size() == 32);
  const auto loudest = std::max_element(levels.begin(), levels.end()) - levels.begin();
  // 32 log bands over 35 Hz..16 kHz: 1 kHz sits in band floor(32 * log(1000/35) / log(16000/35)).
  const auto expected = static_cast<long>(32 * std::log(1000.0 / 35) / std::log(16000.0 / 35));
  CHECK(loudest == expected);
  CHECK(levels[static_cast<std::size_t>(loudest)] > 0.8f);
  CHECK(levels[2] < 0.1f);  // far below the tone stays quiet
  CHECK(s.peaks()[static_cast<std::size_t>(loudest)] >= levels[static_cast<std::size_t>(loudest)]);

  for (int i = 0; i < 240; ++i) s.update({}, 0, 32, 1.0f / 60);  // peak caps hold, then drift down
  for (float v : s.levels()) CHECK(v == 0.0f);
  for (float v : s.peaks()) CHECK(v < 0.01f);
}

TEST_CASE("spectrum: bass energy follows low tones but not high ones") {
  SpectrumAnalyzer low, high;
  for (int i = 0; i < 30; ++i) {
    low.update(sine(70.0f, 44100), 44100, 24, 1.0f / 60);
    high.update(sine(5000.0f, 44100), 44100, 24, 1.0f / 60);
  }
  CHECK(low.bass() > 0.3f);
  CHECK(high.bass() < 0.05f);
}

TEST_CASE("blur_image smooths a hard edge without shifting it or changing its size") {
  QImage img(40, 10, QImage::Format_RGB32);
  for (int y = 0; y < 10; ++y)
    for (int x = 0; x < 40; ++x) img.setPixel(x, y, x < 20 ? qRgb(0, 0, 0) : qRgb(255, 255, 255));
  const QImage out = blur_image(img, 3);
  REQUIRE(out.size() == img.size());
  CHECK(qRed(out.pixel(0, 5)) == 0);    // far from the edge: unchanged
  CHECK(qRed(out.pixel(39, 5)) == 255);
  const int a = qRed(out.pixel(18, 5)), b = qRed(out.pixel(21, 5));
  CHECK(a > 0);  // the edge became a gradient
  CHECK(b < 255);
  CHECK(a < b);
}
