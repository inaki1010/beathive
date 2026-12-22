#pragma once
#include <QDialog>
#include <QStringList>
#include <optional>
#include <unordered_set>
#include <vector>

#include "core/db/sqlite.hpp"
#include "core/tags/tag_io.hpp"

class QFormLayout;
class QLineEdit;

namespace bh::ui {

// Edits the tags of one song or of many at once. Only fields the user actually changed are
// written; where the songs differ the field says so and, left alone, every song keeps its own.
class TagDialog : public QDialog {
  Q_OBJECT
 public:
  TagDialog(const std::vector<Track>& tracks, bool album, QWidget* parent = nullptr);
  void apply_to(TagData& tags) const;
  const QString& cover_path() const { return cover_path_; }
  bool changes_anything() const;

 private:
  enum Field { Title, Artists, Album, AlbumArtists, Genres, Composers, Comment, TrackNo, DiscNo, Year, FieldCount };
  struct Row {
    QLineEdit* edit = nullptr;
    QString before;
  };
  static QString text_of(Field f, const TagData& t);
  void add(QFormLayout* form, Field f, const QString& label, const std::vector<Track>& tracks);
  bool changed(Field f) const;

  Row rows_[FieldCount];
  QString cover_path_;
};

// Writes tag changes to the files and the library, remembering what was there so the last batch
// can be undone.
class TagWriter {
 public:
  struct Change {
    Track track;   // as it is now
    TagData tags;  // as it should be
  };
  struct Outcome {
    int saved = 0;
    QStringList failed;  // "file: reason"
  };
  explicit TagWriter(db::Database& db) : db_(db) {}

  // `cover` goes into every file, replacing any cover picked for these songs (and with
  // `whole_album` for their albums). Files in `busy` are open in the player and get replaced
  // whole instead of rewritten in place.
  Outcome write(const std::vector<Change>& changes, const std::optional<tags::CoverArt>& cover, bool whole_album,
                const std::unordered_set<std::int64_t>& busy);
  bool can_undo() const { return !undo_.empty(); }
  int undo_count() const { return static_cast<int>(undo_.size()); }
  Outcome undo(const std::unordered_set<std::int64_t>& busy);

 private:
  struct Before {
    TrackId id;
    std::filesystem::path path;
    TagData tags;
    std::optional<tags::CoverArt> cover;  // set when the batch replaced it; no data = there was none
    ArtId scanned_art, track_choice, album_choice;
    AlbumKey album;
    bool album_choice_cleared = false;
  };
  db::Database& db_;
  std::vector<Before> undo_;
};

}  // namespace bh::ui
