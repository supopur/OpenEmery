#pragma once
// The "New map" dialog (docs/editor.md "Maps"): name, size and shape, ground height and time of day.
// The size arithmetic is in oe/editor/map_files.hpp.

#include "oe/editor/map_files.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <string>

namespace oe::editor_app {

class NewMapDialog {
  public:
    // Starts over, with a name that is free in the mod at `mod`.
    void open(const std::filesystem::path& mod);
    // Draws the popup; true once it has closed. `create` answers why it failed, or nothing, and
    // that answer is kept in `error`.
    bool draw(const std::filesystem::path& mod, std::string& error, const std::function<std::string()>& create);
    std::string name() const { return name_.data(); }
    editor::NewMapOptions options() const;
    // Whether the mod has something under Maps/<name> already.
    static bool taken(const std::filesystem::path& mod, const std::string& name);

  private:
    void apply_shape();
    void preview() const;

    std::array<char, 64> name_{};
    std::array<char, 16> time_{};
    editor::MapChunks size_;
    int preset_ = 1, shape_ = 0; // indices into the dialog's lists
    bool portrait_ = false, daylight_ = true;
    float ground_m_ = 0;
};

} // namespace oe::editor_app
