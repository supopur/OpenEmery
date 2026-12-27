#pragma once
// `look.toml` (docs/modding/look.md): the light and colour of the picture (model::Look). Anything
// wrong inside a file is left out with a warning; the reader does not crash on bad input.

#include "oe/core/result.hpp"
#include "oe/model/look.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

// A mod's look for every map; a map's own is <map path without extension>.look.toml.
inline constexpr std::string_view kLookFile = "OpenEmery/look.toml";

// Which scene styles a file's look applies to.
enum class LookStyle : std::uint8_t { Any, Classic, Photographic };

// One file. `look` holds only what the file sets.
struct LookFile {
    LookStyle style = LookStyle::Any;
    model::Look look;
    std::vector<std::string> warnings;
};

// Fails only on bad TOML, an unknown version or a file over 256 KB.
Result<LookFile> read_look(std::string_view text);

// The text of data/engine/OpenEmery/look.toml, built into the program.
std::string_view built_in_look_text();

// The text of data/engine/OpenEmery/sky.toml: the standard sky's weather, under every other look.
std::string_view built_in_sky_text();

// The text of a colour preset of data/engine/OpenEmery/Looks ("photoreal", ...), built in; empty: no
// such preset.
std::string_view look_preset_text(std::string_view name);

// Lays `over` on `look`: each parameter it sets (its whole course over the day), each weather value
// and, if it has any, its lookup tables and sky pictures replace what was there.
void apply_look_layer(const model::Look& over, model::Look& look);

// A file that reads back as `values` at all hours (the F12 panel's "Save"): only what differs from
// the defaults.
std::string write_look(const model::LookValues& values, std::string_view lut,
                       std::string_view sky_image = {});

} // namespace oe::codec::native
