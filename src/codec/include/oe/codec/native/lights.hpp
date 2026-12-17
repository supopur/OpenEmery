#pragma once
// The light sidecar `<prototype>.oelights.toml` (docs/modding/vehicle-lights.md): TOML, schema
// kind "lights". Its [lights] table is the one the native prototype format will hold, so the
// editor writes the same data later. Ranges are metres in the file, units in the model.

#include "oe/codec/native/toml.hpp"
#include "oe/core/result.hpp"
#include "oe/model/light_setup.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

inline constexpr std::int64_t kLightSchema = 1;

struct LightSetupFile {
    model::LightSetup setup;
    std::vector<std::string> warnings; // what was left out or clamped, and why
};

// Fails on bad TOML, another kind or a newer schema; anything else wrong inside is left out with
// a warning. Never crashes on bad input.
Result<LightSetupFile> read_light_setup(std::string_view text);

// The same from a table that has `schema`, `kind = "lights"` and `[lights]` (a native prototype
// holds that table as a part of its own).
Result<LightSetupFile> light_setup_from_table(const Table& root);
// The table `write_light_setup` writes.
Table light_setup_table(const model::LightSetup& setup);

// The canonical text: the same data always gives the same bytes. Lists with ids are sorted.
std::string write_light_setup(const model::LightSetup& setup);

// The prototype's sidecar name: "a/b.e4p" -> "a/b.oelights.toml".
std::string light_setup_path(std::string_view prototype_path);

} // namespace oe::codec::native
