#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "core/model/error.hpp"
#include "core/model/track.hpp"

namespace bh::tags {

struct CoverArt {
  std::vector<unsigned char> data;
  std::string mime_type;
};

struct TagFile {
  TagData tags;
  AudioProperties audio;
  std::optional<CoverArt> cover;  // only filled when ReadOptions::want_cover
};

struct ReadOptions {
  bool want_cover = false;
};

// True for file extensions the library imports (case-insensitive, with leading dot).
bool is_supported_extension(const std::filesystem::path& p);

// Safe to call concurrently on different files.
Result<TagFile> read_tags(const std::filesystem::path& file, ReadOptions opt = {});

// Writes the editable fields of `tags` into the file, leaving unrelated
// properties and embedded pictures untouched. A `cover` replaces the embedded pictures; one with
// no data removes them.
//
// With `replace_whole_file`, the tags are written into a copy that then replaces the original in
// one rename, so a reader that has the file open (the player) keeps reading the old, unchanged
// file instead of audio that moves under it. Falls back to writing in place where the rename isn't
// possible (e.g. an open file on Windows).
Result<void> write_tags(const std::filesystem::path& file, const TagData& tags,
                        const std::optional<CoverArt>& cover = std::nullopt, bool replace_whole_file = false);

// Best embedded picture (front cover preferred), if any.
Result<std::optional<CoverArt>> read_cover(const std::filesystem::path& file);

}  // namespace bh::tags
