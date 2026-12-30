#pragma once
// The livery field of a vehicle or person: the strip behind its name in the game's new interface, shown as
// the game draws it, with the engine's strips and the mod's (OpenEmery/Liveries) to choose from.

#include "map_view.hpp"
#include "workspace.hpp"

#include "oe/model/ui.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

struct ImDrawList;
struct ImVec2;

namespace oe::editor_app {

class LiveryPicker {
  public:
    // `scripted`: what the file dialog answers while a UI script runs; empty: it is shown.
    LiveryPicker(drivers::Renderer& renderer, assets::AssetLoader& loader, Workspace& workspace,
                 const std::string* scripted);
    ~LiveryPicker();
    LiveryPicker(const LiveryPicker&) = delete;
    LiveryPicker& operator=(const LiveryPicker&) = delete;

    // `value`: the path of the picture, empty for that of the unit's service. True when it was changed.
    // `name`: shown when the game has no name for the unit.
    bool field(const std::string& prototype, const std::string& name, std::string& value);
    // Once: a picture was written into the mod.
    bool take_added() { return std::exchange(added_, false); }

  private:
    struct Strip {
        std::uint64_t image = 0; // 0: cannot be read
        float aspect = 1;
        bool light = false;
    };
    const Strip& strip(const std::string& path);
    void draw(ImDrawList& list, ImVec2 from, ImVec2 to, const std::string& path, const char* text);
    bool row(const char* label, const std::string& path, bool chosen);
    void look_up(const std::string& prototype); // its service and its name in the game
    std::string import(const std::string& file); // its path in the mod, or empty with error_ set

    drivers::Renderer& renderer_;
    assets::AssetLoader& loader_;
    Workspace& workspace_;
    const std::string* scripted_;
    std::unordered_map<std::string, Strip> strips_;
    std::unique_ptr<model::UnitCatalog> catalog_; // with texts_, read when a unit first asks
    model::StringTable texts_;
    std::string unit_, title_; // the prototype looked up last, and its name
    model::Service service_ = model::Service::Count;
    std::array<char, 96> search_{};
    std::string error_;
    bool importing_ = false, added_ = false;
};

} // namespace oe::editor_app
