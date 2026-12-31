#pragma once
// The player's recordings and films: folders `replays` (*.oereplay) and `films` (*.oefilm) of the
// preferences. Paths are UTF-8.

#include "oe/core/result.hpp"
#include "oe/net/replay.hpp"
#include "oe/studio/project.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace oe::viewer {

struct StudioFile {
    std::string path, name; // name: the file's, without its ending
    std::int64_t modified = 0; // seconds since 1970
    std::uint64_t bytes = 0;
    bool film = false;
    // Of a replay its head; of a film map, mods (names only) and length.
    net::ReplayInfo info;
    std::string problem; // why it cannot be opened (damaged, another protocol version); empty: it can
};

Result<std::string> replays_folder(); // made if missing; ends in a separator
Result<std::string> films_folder();
// Newest first. Reads the heads only; call it off the frame thread with many files.
std::vector<StudioFile> list_studio_files();
Result<StudioFile> read_studio_file(const std::string& path);
// A name for a new file in `folder` that is not taken: "<stem>.ending", "<stem>_2.ending", ...
std::string free_name(const std::string& folder, const std::string& stem, const std::string& ending);
Result<void> rename_studio_file(const std::string& path, const std::string& name); // its new name
Result<void> trash_studio_file(const std::string& path); // into the folder `deleted` beside it

// Films are written to a temporary name first. read_film's warnings go to stderr.
Result<void> write_film(const std::string& path, const studio::Project& project);
Result<studio::Project> read_film(const std::string& path);

} // namespace oe::viewer
