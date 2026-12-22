#include "ui/tag_editor.hpp"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <algorithm>

#include "core/db/art_repo.hpp"
#include "core/db/cover_repo.hpp"
#include "core/db/track_repo.hpp"
#include "core/util/hash.hpp"
#include "core/util/text.hpp"
#include "ui/qt_util.hpp"

namespace bh::ui {

namespace {

QString pair_text(std::optional<int> n, std::optional<int> total) {
  if (!n) return {};
  return total ? QString("%1/%2").arg(*n).arg(*total) : QString::number(*n);
}

std::vector<std::string> split_names(const QString& s) { return text::split_multi(stdstr(s), ";"); }

void parse_pair(const QString& s, std::optional<int>& n, std::optional<int>& total) {
  const auto parts = s.split('/');
  bool ok = false;
  const int first = parts[0].trimmed().toInt(&ok);
  n = ok ? std::optional(first) : std::nullopt;
  total.reset();
  if (parts.size() > 1)
    if (const int second = parts[1].trimmed().toInt(&ok); ok) total = second;
}

}  // namespace

QString TagDialog::text_of(Field f, const TagData& t) {
  switch (f) {
    case Title: return qs(t.title);
    case Artists: return qs(text::join(t.artists));
    case Album: return qs(t.album);
    case AlbumArtists: return qs(text::join(t.album_artists));
    case Genres: return qs(text::join(t.genres));
    case Composers: return qs(text::join(t.composers));
    case Comment: return qs(t.comment);
    case TrackNo: return pair_text(t.track_no, t.track_total);
    case DiscNo: return pair_text(t.disc_no, t.disc_total);
    case Year: return t.year ? QString::number(*t.year) : QString();
    case FieldCount: break;
  }
  return {};
}

void TagDialog::add(QFormLayout* form, Field f, const QString& label, const std::vector<Track>& tracks) {
  auto* edit = new QLineEdit(this);
  edit->setObjectName(QString("tag_field_%1").arg(static_cast<int>(f)));
  edit->setMinimumWidth(340);
  const QString first = tracks.empty() ? QString() : text_of(f, tracks.front().tags);
  const bool same = std::all_of(tracks.begin(), tracks.end(), [&](const Track& t) { return text_of(f, t.tags) == first; });
  if (same) {
    edit->setText(first);
  } else {
    const QString keep = tr("Different values: left as they are"), clear = tr("Will be cleared on every song");
    edit->setPlaceholderText(keep);
    connect(edit, &QLineEdit::textEdited, edit, [edit, clear] { edit->setPlaceholderText(clear); });
  }
  rows_[f] = {edit, same ? first : QString()};
  form->addRow(label, edit);
}

TagDialog::TagDialog(const std::vector<Track>& tracks, bool album, QWidget* parent) : QDialog(parent) {
  setWindowTitle(album ? tr("Edit album metadata") : tr("Edit song metadata"));
  auto* form = new QFormLayout(this);
  form->setContentsMargins(20, 18, 20, 16);
  form->setSpacing(9);
  const bool many = album || tracks.size() > 1;
  if (many) {
    auto* note = new QLabel(tr("Editing %1 songs. Only the fields you change are written.").arg(tracks.size()), this);
    note->setObjectName("empty_hint");
    note->setWordWrap(true);
    form->addRow(note);
  }
  // A title or track number shared by several songs is never what anyone wants.
  if (!many) add(form, Title, tr("Title"), tracks);
  add(form, Artists, tr("Artist(s)"), tracks);
  add(form, Album, tr("Album"), tracks);
  add(form, AlbumArtists, tr("Album artist(s)"), tracks);
  add(form, Genres, tr("Genre(s)"), tracks);
  add(form, Composers, tr("Composer(s)"), tracks);
  add(form, Year, tr("Year"), tracks);
  if (!many) add(form, TrackNo, tr("Track number / total"), tracks);
  add(form, DiscNo, tr("Disc number / total"), tracks);
  add(form, Comment, tr("Comment"), tracks);
  for (Field f : {Artists, AlbumArtists, Genres, Composers}) rows_[f].edit->setToolTip(tr("Separate several with a semicolon (;)"));

  auto* cover = new QPushButton(tr("Choose cover image…"), this);
  form->addRow(tr("Artwork"), cover);
  connect(cover, &QPushButton::clicked, this, [this, cover] {
    QFileDialog picker(this, tr("Choose cover image"));
    picker.setFileMode(QFileDialog::ExistingFile);
    picker.setNameFilter(tr("Images (*.jpg *.jpeg *.png *.webp)"));
    // A nested native picker can close its modal parent on some desktop platforms.
    picker.setOption(QFileDialog::DontUseNativeDialog);
    if (picker.exec() == QDialog::Accepted && !picker.selectedFiles().isEmpty()) {
      cover_path_ = picker.selectedFiles().front();
      cover->setText(QFileInfo(cover_path_).fileName());
    }
  });

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
  form->addRow(buttons);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

// Typing something and deleting it again counts: that is how a mixed field is cleared.
bool TagDialog::changed(Field f) const {
  const Row& r = rows_[f];
  return r.edit && (r.edit->text() != r.before || (r.before.isEmpty() && r.edit->isModified()));
}

bool TagDialog::changes_anything() const {
  if (!cover_path_.isEmpty()) return true;
  for (int f = 0; f < FieldCount; ++f)
    if (changed(static_cast<Field>(f))) return true;
  return false;
}

void TagDialog::apply_to(TagData& t) const {
  auto value = [this](Field f) { return rows_[f].edit->text().trimmed(); };
  if (changed(Title)) t.title = stdstr(value(Title));
  if (changed(Artists)) t.artists = split_names(value(Artists));
  if (changed(Album)) t.album = stdstr(value(Album));
  if (changed(AlbumArtists)) t.album_artists = split_names(value(AlbumArtists));
  if (changed(Genres)) t.genres = split_names(value(Genres));
  if (changed(Composers)) t.composers = split_names(value(Composers));
  if (changed(Comment)) t.comment = stdstr(value(Comment));
  if (changed(TrackNo)) parse_pair(value(TrackNo), t.track_no, t.track_total);
  if (changed(DiscNo)) parse_pair(value(DiscNo), t.disc_no, t.disc_total);
  if (changed(Year)) {
    bool ok = false;
    const int y = value(Year).toInt(&ok);
    t.year = ok ? std::optional(y) : std::nullopt;
  }
}

// ------------------------------------------------------------------- TagWriter

TagWriter::Outcome TagWriter::write(const std::vector<Change>& changes, const std::optional<tags::CoverArt>& cover,
                                    bool whole_album, const std::unordered_set<std::int64_t>& busy) {
  Outcome out;
  if (changes.empty()) return out;
  db::TrackRepo repo(db_);
  db::CoverRepo choices(db_);
  ArtId art;
  if (cover) {
    auto id = db::ArtRepo(db_).get_or_create(content_hash(cover->data), "embedded:" + to_utf8(changes.front().track.file.path));
    if (!id) {
      out.failed << qs(id.error().message);
      return out;
    }
    art = *id;
  }

  std::vector<Before> undo;
  for (const auto& c : changes) {
    const QString name = from_path(c.track.file.path.filename());
    Before before{c.track.id, c.track.file.path, c.track.tags, std::nullopt, {}, {}, {}, album_key_of(c.track), false};
    TagData tags = c.tags;
    if (cover) {
      auto old = tags::read_cover(before.path);
      before.cover = old && *old ? std::move(**old) : tags::CoverArt{};
      if (auto r = choices.scanned_art(before.id); r && *r) before.scanned_art = **r;
      if (auto r = choices.track_choice(before.id); r && *r) before.track_choice = **r;
      if (auto r = choices.album_choice(before.album); r && *r) before.album_choice = **r;
      before.album_choice_cleared = whole_album;
      tags.has_embedded_art = true;
    }
    if (auto r = tags::write_tags(before.path, tags, cover, busy.contains(before.id.value)); !r) {
      out.failed << name + ": " + qs(r.error().message);
      continue;
    }
    undo.push_back(before);  // the file has changed, whatever happens to the library entry below
    auto saved = repo.update_tags(before.id, tags);
    if (saved && cover) {
      saved = repo.set_art(before.id, art);
      // A cover written into the files is what the user wants to see: drop any earlier pick.
      if (saved) saved = choices.set_track_choice(before.id, ArtId{});
      if (saved && whole_album) saved = choices.set_album_choice(before.album, ArtId{});
    }
    if (!saved) {
      out.failed << name + ": " + qs(saved.error().message);
      continue;
    }
    ++out.saved;
  }
  if (!undo.empty()) undo_ = std::move(undo);
  return out;
}

TagWriter::Outcome TagWriter::undo(const std::unordered_set<std::int64_t>& busy) {
  Outcome out;
  db::TrackRepo repo(db_);
  db::CoverRepo choices(db_);
  for (const auto& b : std::exchange(undo_, {})) {
    auto r = tags::write_tags(b.path, b.tags, b.cover, busy.contains(b.id.value));
    if (r) r = repo.update_tags(b.id, b.tags);
    if (r && b.cover) {
      r = repo.set_art(b.id, b.scanned_art);
      if (r) r = choices.set_track_choice(b.id, b.track_choice);
      if (r && b.album_choice_cleared) r = choices.set_album_choice(b.album, b.album_choice);
    }
    if (r) ++out.saved;
    else out.failed << from_path(b.path.filename()) + ": " + qs(r.error().message);
  }
  return out;
}

}  // namespace bh::ui
