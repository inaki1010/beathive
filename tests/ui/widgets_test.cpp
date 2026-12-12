#include <QTemporaryDir>
#include <QFile>
#include "core/util/hash.hpp"
#include <QImage>
#include <QPainter>
#include <QSignalSpy>
#include <QtTest/QtTest>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/db/art_repo.hpp"
#include "db_test_util.hpp"
#include "fs_test_util.hpp"
#include "ui/controls.hpp"
#include "ui/cover_cache.hpp"
#include "ui/qt_util.hpp"
#include "ui/glyphs.hpp"
#include "ui/theme.hpp"

using namespace bh::ui;

namespace {
int painted_pixels(const QImage& img) {
  int n = 0;
  for (int y = 0; y < img.height(); ++y)
    for (int x = 0; x < img.width(); ++x) n += qAlpha(img.pixel(x, y)) > 0;
  return n;
}
}  // namespace

TEST_CASE("a click on the seek slider jumps there and reports the new position on release") {
  SeekSlider s;
  s.resize(206, 18);
  s.setRange(0, 1000);
  s.show();
  REQUIRE(QTest::qWaitForWindowExposed(&s));

  QSignalSpy pressed(&s, &QSlider::sliderPressed), released(&s, &QSlider::sliderReleased);
  QTest::mouseClick(&s, Qt::LeftButton, {}, QPoint(103, 9));  // the middle of the bar
  CHECK(pressed.count() == 1);
  CHECK(released.count() == 1);
  CHECK(s.value() == Catch::Approx(500).margin(10));
  QTest::mouseClick(&s, Qt::LeftButton, {}, QPoint(0, 9));  // the far left edge
  CHECK(s.value() == 0);
  QTest::mouseClick(&s, Qt::LeftButton, {}, QPoint(205, 9));  // the far right edge
  CHECK(s.value() == 1000);
}

TEST_CASE("every glyph paints something, and paints nothing outside its box") {
  const QColor ink(255, 255, 255);
  for (int g = static_cast<int>(Glyph::Play); g <= static_cast<int>(Glyph::SortDown); ++g) {
    QImage img(64, 64, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    {
      QPainter p(&img);
      paint_glyph(p, static_cast<Glyph>(g), QRectF(16, 16, 32, 32), ink);
    }
    INFO("glyph " << g);
    CHECK(painted_pixels(img) > 20);
    // The 16px margin around the 32px box stays clear (allowing for a soft stroke edge).
    for (int i = 0; i < 64; ++i) {
      CHECK(qAlpha(img.pixel(i, 0)) == 0);
      CHECK(qAlpha(img.pixel(0, i)) == 0);
      CHECK(qAlpha(img.pixel(i, 63)) == 0);
      CHECK(qAlpha(img.pixel(63, i)) == 0);
    }
  }
}

TEST_CASE("a glyph icon recolours when selected and greys out when disabled") {
  const QIcon icon = glyph_icon(Glyph::Note, Qt::white, Qt::red);
  auto center = [&](QIcon::Mode m) {
    const QImage img = icon.pixmap(QSize(32, 32), m).toImage();
    for (int y = 0; y < img.height(); ++y)
      for (int x = 0; x < img.width(); ++x)
        if (qAlpha(img.pixel(x, y)) > 250) return QColor(img.pixel(x, y));
    return QColor();
  };
  CHECK(center(QIcon::Normal) == QColor(Qt::white));
  CHECK(center(QIcon::Selected) == QColor(Qt::red));
  CHECK(center(QIcon::Disabled) == theme().faint);
}

TEST_CASE("the cover view is square and falls back to a placeholder") {
  CoverView c;
  CHECK(c.heightForWidth(300) == 300);
  c.resize(120, 120);
  c.show();
  REQUIRE(QTest::qWaitForWindowExposed(&c));
  QPixmap pm(40, 20);  // not square: must not crash while cropping
  pm.fill(Qt::green);
  c.set_pixmap(pm);
  CHECK_FALSE(c.grab().isNull());
  c.set_pixmap({});
  CHECK_FALSE(c.grab().isNull());
}

TEST_CASE("the cover cache stays within its memory budget and can hand back any cached size") {
  bh::testutil::TempDir dir("cover_cache");
  auto db = bh::testutil::open_db();
  bh::db::ArtRepo art(db);
  std::vector<bh::ArtId> ids;
  for (int i = 0; i < 6; ++i) {
    const auto path = dir.path / ("c" + std::to_string(i) + ".png");
    QImage img(1200, 1200, QImage::Format_RGB32);
    img.fill(QColor::fromHsv(i * 50, 200, 200));
    REQUIRE(img.save(from_path(path)));
    QFile f(from_path(path));
    REQUIRE(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    const std::vector<unsigned char> data(bytes.begin(), bytes.end());
    ids.push_back(*art.get_or_create(bh::content_hash(data), "file:" + path.string()));
  }

  CoverCache covers(db, 3 * 256 * 256 * 4 + 1024);  // room for three 256px covers
  for (auto id : ids) {
    const QPixmap pm = covers.get(id, 256);
    CHECK(pm.width() == 256);  // decoded straight to the asked size
    CHECK(covers.bytes() <= 3 * 256 * 256 * 4 + 1024);
  }
  CHECK(covers.cached_any(ids.front(), 256).isNull());  // the oldest were let go
  CHECK(covers.cached_any(ids.back(), 384).width() == 256);  // a smaller size stands in
  CHECK(covers.cached_any(ids.back(), 128).width() == 256);  // a larger size stands in
  CHECK(covers.get(ids.front(), 256).width() == 256);  // and a dropped cover loads again
}

#include "ui/updater.hpp"
TEST_CASE("updater compares release versions") {
  using bh::ui::Updater;
  CHECK(Updater::newer("v0.1.27", "0.1.26"));
  CHECK(Updater::newer("v0.2.0", "0.1.99"));
  CHECK(Updater::newer("v0.1.10", "0.1.9"));
  CHECK_FALSE(Updater::newer("v0.1.26", "0.1.26"));
  CHECK_FALSE(Updater::newer("v0.1.25", "0.1.26"));
  CHECK_FALSE(Updater::newer("v0.1.27", ""));  // development builds never update
  CHECK_FALSE(Updater::newer("garbage", "0.1.26"));
}

#include "ui/lastfm_scrobbler.hpp"
TEST_CASE("the scrobble point follows the chosen percentage and/or time") {
  using namespace std::chrono;
  QTemporaryDir dir;
  QSettings s(dir.filePath("s.ini"), QSettings::IniFormat);
  bh::ui::LastFmScrobbler lfm(s);
  CHECK(lfm.scrobble_point(minutes(3)) == milliseconds(90s));      // default: half...
  CHECK(lfm.scrobble_point(minutes(20)) == milliseconds(minutes(4)));  // ...or 4 minutes, whichever first
  CHECK_FALSE(lfm.scrobble_point(seconds(25)));                      // too short for Last.fm
  lfm.set_rule({true, 80, false, 4});
  CHECK(lfm.scrobble_point(minutes(10)) == milliseconds(minutes(8)));
  lfm.set_rule({false, 50, true, 6});
  CHECK(lfm.scrobble_point(minutes(10)) == milliseconds(minutes(6)));
  CHECK_FALSE(lfm.scrobble_point(minutes(5)));                       // never reaches 6 minutes
  lfm.set_rule({true, 10, true, 1});                                 // below Last.fm's minimums
  CHECK(lfm.rule().percent == 50);
  CHECK(lfm.rule().minutes == 4);
}

TEST_CASE("a cover whose recorded file now holds another picture isn't shown as that picture") {
  bh::testutil::TempDir dir("cover_stale");
  auto db = bh::testutil::open_db();
  bh::db::ArtRepo art(db);
  const auto path = dir.path / "cover.png";
  auto save = [&](QColor c) {
    QImage img(64, 64, QImage::Format_RGB32);
    img.fill(c);
    REQUIRE(img.save(from_path(path)));
    QFile f(from_path(path));
    REQUIRE(f.open(QIODevice::ReadOnly));
    const QByteArray b = f.readAll();
    return bh::content_hash(std::vector<unsigned char>(b.begin(), b.end()));
  };
  const auto red = *art.get_or_create(save(Qt::red), "file:" + path.string());
  save(Qt::blue);  // the file is replaced afterwards
  CoverCache covers(db);
  CHECK(covers.get(red, 64).isNull());  // not the blue image now sitting at that path
}
