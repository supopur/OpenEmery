#pragma once
// The picker of materials and pictures: a drop-down with tiles (balls for materials) and a search,
// used by the surfaces of a map, the paint brush and the maps of a material. Also the drag and drop
// of both from the asset browser.

#include "thumbnails.hpp"

#include "oe/editor/asset_index.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace oe::editor_app {

// Drag and drop payloads of the asset browser: the asset's path, without a device.
inline constexpr const char* kMaterialPayload = "oe.material";
inline constexpr const char* kTexturePayload = "oe.texture";

enum class PickSet : std::uint8_t {
    Surface, // materials, and the pictures a detail polygon can name (as it names them)
    Materials,
    Textures, // any picture, by its whole path: the maps of a material
};

// The name a detail polygon stores for a picture under "textures/"; "" for any other file.
std::string surface_picture_name(std::string_view path);

// Fills the line. True when `value` was chosen; with `none`, a first row that clears it.
bool picture_picker(const char* id, const editor::AssetIndex* assets, Thumbnails* thumbnails, PickSet set,
                    std::string& value, const char* none = nullptr);
// The same as a popup opened with ImGui::OpenPopup(id) by the caller.
bool picture_popup(const char* id, const editor::AssetIndex* assets, Thumbnails* thumbnails, PickSet set,
                   std::string& value, const char* none = nullptr);
// A dragged material or picture let go on the last item: what `set` would store for it.
std::optional<std::string> accept_picture_drop(PickSet set);

} // namespace oe::editor_app
