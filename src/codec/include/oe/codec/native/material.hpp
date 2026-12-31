#pragma once
// `<name>.oemat.toml` (docs/formats/native-material.md) <-> model::SurfaceMaterial.

#include "oe/codec/native/toml.hpp"
#include "oe/core/result.hpp"
#include "oe/model/surface_material.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

inline constexpr std::string_view kMaterialSuffix = ".oemat.toml";
// Is this path a material (and not a picture)? Case does not matter.
bool is_material_path(std::string_view path);
// "Materials/Ground/cobblestone.oemat.toml" -> "cobblestone".
std::string material_name(std::string_view path);

// `file` is the material's own path: the paths inside are relative to it unless they start with
// "Materials/", "Textures/", another folder of the game (they hold a '/' and exist from the root) or a
// device ("mod:"). Relative ones start with "./" or name a file or folder beside it. `exists` decides.
using MaterialExists = std::function<bool(const std::string&)>;
// Reads the material and what it `extends` (through `read`), with every path made whole. Unknown keys and
// values out of range go to `warnings` and are left out or cut.
using MaterialReader = std::function<Result<Bytes>(const std::string&)>;
Result<model::SurfaceMaterial> read_material(const std::string& file, const MaterialReader& read,
                                             const MaterialExists& exists,
                                             std::vector<std::string>* warnings = nullptr);

// The file's text. Values that are the default are left out; paths under the file's folder are written
// relative to it. With `extends`, only what differs from `parent`.
std::string write_material(const model::SurfaceMaterial& material, const std::string& file,
                           const std::string& extends = {}, const model::SurfaceMaterial* parent = nullptr);
// What the file extends, or empty.
std::string material_parent(ByteView data);

// `<model file>.materials.toml` ("Models/a.v3o.materials.toml", for .glb and .gltf too): which material the
// surfaces of a model wear instead of their own. A slot is the name of a mesh material, or its number ("0").
//   schema = 1, kind = "material_slots", [slots] body = "Materials/red_paint.oemat.toml"
inline constexpr std::string_view kSlotsSuffix = ".materials.toml";
struct MaterialSlot {
    std::string slot;     // as written
    std::string material; // from the root of the game's files
    bool operator==(const MaterialSlot&) const = default;
};
Result<std::vector<MaterialSlot>> read_material_slots(ByteView data);
std::string write_material_slots(const std::vector<MaterialSlot>& slots);
// The material of mesh material `index` called `name`, or empty. The name wins over the number.
std::string slot_material(const std::vector<MaterialSlot>& slots, std::string_view name, std::size_t index);

} // namespace oe::codec::native
