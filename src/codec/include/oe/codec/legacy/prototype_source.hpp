#pragma once
// Where the engine gets a prototype from. A prototype `a/b.e4p` is read from `a/b.oeproto.toml`
// when that file is there (the native one wins, D-116), else from the legacy `.e4p`. Both give the
// same thing, so the rest of the engine does not care. The only place that pairs the two names.
//
// `convert_prototype` is the editor's conversion: an `.e4p` (and a light sidecar) as a native
// prototype with every lamp as a light of its own.

#include "oe/codec/legacy/vehicle_sizes.hpp" // FileReader
#include "oe/codec/native/prototype.hpp"
#include "oe/core/result.hpp"
#include "oe/model/prototype.hpp"

#include <optional>
#include <string>
#include <vector>

namespace oe::codec::legacy {

// A legacy prototype as a native one: the tree without `<lights>`, the lamps, and `sidecar` (the
// light setup next to the file, or null) with its `hide` and `move` entries applied to the lamps.
// `source` is the file's path, kept as the origin.
model::PrototypeDefinition convert_prototype(const model::PropertyDocument& doc, const std::string& source,
                                             const model::LightSetup* sidecar = nullptr);

struct PrototypeSource {
    // The prototype's properties: the whole legacy tree, or the native one (without `<lights>`).
    model::PropertyDocument tree;
    // Its own lamps (a legacy file's `<lights>`, or the native `[[lamp]]` list).
    std::vector<model::Light> lamps;
    // From a native file only: the light setup. A legacy file's sidecar is read by the caller.
    model::LightSetup setup;
    bool native = false;
    // The file that was read ("Prototypes/x.oeproto.toml" or the legacy path).
    std::string file;
    std::vector<std::string> warnings;
};

// Every file that can hold the prototype a reference names, in the order the engine tries them.
// For code that asks whether a prototype is there, or which mount has it.
std::vector<std::string> prototype_file_names(const std::string& path);

// Reads `path` (a legacy or native prototype path), the native file first. Fails when neither can
// be read; a native file that is broken is an error too (it is not replaced by the legacy one, so
// that a mistake shows).
Result<PrototypeSource> read_prototype_source(const FileReader& read, const std::string& path);

// The tree only; for readers of unit, fire or name data.
Result<model::PropertyDocument> read_prototype_tree(const FileReader& read, const std::string& path);

// The complete native form of a prototype of either kind, with `extends` resolved: what the editor
// opens. A legacy prototype is converted (with its light sidecar, if there is one). Fails on a cycle
// or a missing base.
struct OpenedPrototype {
    model::PrototypeDefinition definition; // complete
    bool native = false;                   // a native file was read
    std::string file;                      // the file that was read
    // For a variant: the base's complete table, to see what is inherited and to save only what differs.
    std::optional<native::Table> base;
    std::vector<std::string> warnings;
};
Result<OpenedPrototype> open_prototype(const FileReader& read, const std::string& path);

// The complete table of the prototype at `path` (native or legacy), as a base of a variant is.
Result<native::Table> prototype_table_of(const FileReader& read, const std::string& path);

} // namespace oe::codec::legacy
