#pragma once
// The menus' Studio page: the player's films and recordings (docs/studio-plan.md).

#include "game.hpp"
#include "studio_files.hpp"

#include <cstddef>
#include <functional>
#include <future>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace oe::game {

class Frontend;

class StudioPage {
  public:
    struct Request {
        bool back = false;
        std::optional<viewer::StudioFile> open;
    };
    void refresh(); // reads the list again, on a worker
    bool busy() const { return loading_.valid(); }
    void release(Frontend& frontend); // gives its pictures back
    // Inside a frame of the frontend. `map_name`: a map as other pages show it.
    Request draw(Frontend& frontend, const std::function<std::string(const std::string&)>& map_name);

  private:
    enum class Dialog : std::uint8_t { None, Rename, Delete };
    const viewer::StudioFile* selected() const;
    void take_list();
    void draw_dialog(Frontend& frontend);

    std::future<std::vector<viewer::StudioFile>> loading_;
    std::vector<viewer::StudioFile> files_;
    std::set<std::string> pictures_; // names given to the frontend's assets
    std::string selected_;           // path
    std::string name_;               // being typed
    Dialog dialog_ = Dialog::None;
    bool started_ = false, again_ = false, listed_ = false;
};

// Mounts the mods of `file` with `mount` if they are not in use and sets game.launch. If it cannot,
// game.message says why.
void open_studio_file(Game& game, const viewer::StudioFile& file,
                      const std::function<bool(std::size_t)>& mount);

} // namespace oe::game
