#include <QFontDatabase>
#include <QImage>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest/QtTest>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <fstream>
#include <numbers>
#include <vector>

#include "fs_test_util.hpp"
#include "ui/app_services.hpp"
#include "ui/lyrics_service.hpp"
#include "ui/qt_util.hpp"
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

TEST_CASE("now playing: clicking a lyric line asks to seek to it, in the bundled lyric font") {
  bh::testutil::TempDir dir("stage_click");
  auto services = bh::ui::AppServices::create(dir.path / "data", true);
  REQUIRE(services);
  {
    std::ofstream lrc(dir.path / "song.lrc");
    lrc << "[00:01.00]First line\n[00:04.50]Second line\n[00:09.25]Third line\n";
  }
  CoverCache covers(services.value()->db);
  LyricsService lyrics(dir.path / "lyrics_cache");
  NowPlayingStage stage(covers, lyrics);
  stage.resize(900, 600);
  bh::Track t;
  t.id = bh::TrackId{1};
  t.file.path = dir.path / "song.flac";
  t.tags.title = "Song";
  stage.set_track(&t);
  stage.set_position(std::chrono::milliseconds{4600}, bh::playback::PlayState::Paused);  // on "Second line"
  stage.show();
  REQUIRE(QTest::qWaitForWindowExposed(&stage));
  QTest::qWait(100);
  CHECK(QFontDatabase::families().contains("Manrope"));

  QSignalSpy seeks(&stage, &NowPlayingStage::seekRequested);
  // The active line sits in the middle of the lyrics area; the stage is centred there.
  const QImage shot = stage.grab().toImage();
  int middle = -1;  // find the bright active line by scanning the centre column downwards
  for (int y = shot.height() / 4; y < shot.height() * 3 / 4 && middle < 0; ++y)
    for (int x = 0; x < shot.width(); ++x)
      if (qGray(shot.pixel(x, y)) > 235) { middle = y + 10; break; }
  REQUIRE(middle > 0);
  QTest::mouseClick(&stage, Qt::LeftButton, {}, QPoint(stage.width() / 2, middle));
  REQUIRE(seeks.count() == 1);
  CHECK(seeks.at(0).at(0).value<std::chrono::milliseconds>() == std::chrono::milliseconds{4500});

  QTest::mouseClick(&stage, Qt::LeftButton, {}, QPoint(stage.width() / 2, 40));  // the header: not a lyric
  CHECK(seeks.count() == 1);
}

TEST_CASE("lyrics: saved next to the song, found again, and removed") {
  bh::testutil::TempDir dir("lyrics_store");
  LyricsService lyrics(dir.path / "cache");
  const auto song = dir.path / "Artist - Song.flac";
  CHECK_FALSE(lyrics.has_lyrics(song));

  const auto saved = lyrics.save(song, "[00:01.00]Hello\n");
  REQUIRE(saved);
  CHECK(*saved == bh::ui::from_path(dir.path / "Artist - Song.lrc"));
  CHECK(lyrics.find(song) == saved);

  std::ofstream(dir.path / "Artist - Song.flac.lrc") << "[00:02.00]Also\n";
  CHECK(lyrics.remove(song) == 2);
  CHECK_FALSE(lyrics.has_lyrics(song));
  CHECK(lyrics.remove(song) == 0);
}

TEST_CASE("lyrics: an unwritable song folder falls back to the cache folder") {
  bh::testutil::TempDir dir("lyrics_cache");
  LyricsService lyrics(dir.path / "cache");
  const auto song = dir.path / "no such folder" / "Song.mp3";  // can't write beside it
  const auto saved = lyrics.save(song, "[00:01.00]Hi\n");
  REQUIRE(saved);
  CHECK(saved->startsWith(bh::ui::from_path(dir.path / "cache")));
  CHECK(lyrics.find(song) == saved);
  CHECK(lyrics.remove(song) == 1);
  CHECK_FALSE(lyrics.has_lyrics(song));
}

TEST_CASE("now playing: the find-online button shows only while the song has no lyrics file") {
  bh::testutil::TempDir dir("stage_button");
  auto services = bh::ui::AppServices::create(dir.path / "data", true);
  REQUIRE(services);
  CoverCache covers(services.value()->db);
  LyricsService lyrics(dir.path / "cache");
  NowPlayingStage stage(covers, lyrics);
  stage.resize(900, 600);
  stage.show();
  REQUIRE(QTest::qWaitForWindowExposed(&stage));
  QPushButton* online = nullptr;
  for (auto* b : stage.findChildren<QPushButton*>())
    if (b->text() == "Find lyrics online") online = b;
  REQUIRE(online);
  CHECK_FALSE(online->isVisible());  // nothing playing

  bh::Track t;
  t.id = bh::TrackId{7};
  t.file.path = dir.path / "Song.flac";
  t.tags.title = "Song";
  t.tags.artists = {"Someone"};
  stage.set_track(&t);
  CHECK(online->isVisible());

  REQUIRE(lyrics.save(t.file.path, "[00:01.00]Line\n"));
  stage.reload_lyrics();
  CHECK_FALSE(online->isVisible());

  lyrics.remove(t.file.path);
  stage.reload_lyrics();
  CHECK(online->isVisible());
}
