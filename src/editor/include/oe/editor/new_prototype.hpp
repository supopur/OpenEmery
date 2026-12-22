#pragma once
// Making a brand new prototype in a mod (docs/editor.md "New prototypes"): from a model with
// working defaults, as a copy of an existing one, or as a variant of it. The file written is a
// native prototype, `<folder>/<file>.oeproto.toml`; it is referred to as `<folder>/<file>.e4p`,
// which the engine reads from the native file (docs/formats/native-prototype.md).

#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/editor/vehicle_edit.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace oe::editor {

enum class PrototypeStart : std::uint8_t {
    Model,   // defaults for the kind around a model
    Copy,    // everything of the source, then on its own
    Variant, // `extends` the source: later changes there reach it
};

struct NewPrototype {
    PrototypeStart start = PrototypeStart::Model;
    PrototypeKind kind = PrototypeKind::Object; // of Model
    std::string source;                         // of Copy and Variant: a path the reader takes
    std::string name;                           // shown in the game
    std::string folder;                         // "Prototypes/Objects/Street"
    std::string file;                           // without extension
    // The model ("Models/a.v3o" or .glb). Empty: the source's own.
    std::string model;
    // Of Model: the model's bounds, for the collision box (model space); none: no box.
    std::optional<Aabb> bounds;
};

// A file name made of a shown name: ASCII letters, digits, '_' and '-'; Latin letters lose their
// accents, spaces become '_'.
std::string file_name_from(std::string_view name);
// Where prototypes of a kind usually are: "Prototypes/Vehicles".
const char* default_folder(PrototypeKind kind);

// The complete definition of a PrototypeStart::Model prototype: the properties the original's
// files have, with values that work, and a box of `bounds` to collide with.
model::PrototypeDefinition blank_prototype(PrototypeKind kind, const std::string& name,
                                           const std::string& model, const std::optional<Aabb>& bounds);

struct CreatedPrototype {
    std::string path;    // "Prototypes/.../x.oeproto.toml", in the mod
    std::string text;    // the file's content
    std::string markers; // the source's marker file, to copy beside it; "" none
};

// Checks the request (name, folder, that nothing of this path exists) and makes the file's text.
// Writes nothing. `read` sees the mod over the game.
Result<CreatedPrototype> make_prototype(const codec::legacy::FileReader& read, const NewPrototype& request);

// make_prototype() and writes it into the mod's folder. Never replaces a file.
Result<CreatedPrototype> create_prototype(const codec::legacy::FileReader& read,
                                          const std::filesystem::path& mod_folder,
                                          const NewPrototype& request);

} // namespace oe::editor
