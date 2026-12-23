#pragma once
// The original game's interface files: dialog layouts (Data/UI/**/*.xml), text
// tables (Specs/metastrings.xml and the files it lists) and the catalogue of
// units that can be called in (Data/Units/**/unit.xml, Specs/portraits.xml).
// See docs/formats/ui-xml.md, docs/formats/strings-xml.md and docs/formats/units.md.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/ui.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace oe::codec::legacy {

// The main menu's scrolling credits, with its inline heading markers removed.
std::string read_credits(ByteView data);

// Reads a file by its path as the original writes it ("base:UI/Game/x.xml",
// "mod:Specs/y.xml"); nullopt if it does not exist.
using FileReader = std::function<std::optional<Bytes>(const std::string& path)>;

// A dialog layout. Style sheets it names are read through `read`; their
// templates and the dialog's own are applied where elements `call` them, and the
// result holds no templates, only resolved elements. Unknown element kinds are
// kept as UiKind::Style elements (named looks such as the minimap's symbols).
Result<model::UiDialog> read_ui_dialog(ByteView data, const FileReader& read);

// The list of text table files of Specs/metastrings.xml, in load order, as written
// ("lang:gui.xml", "mod:Strings/gui.xml").
Result<std::vector<std::string>> read_string_manifest(ByteView data);

// Adds the entries of one text table file to `table` (replacing equal ids).
// Returns the number of entries read.
Result<std::size_t> read_string_table(ByteView data, model::StringTable& table);

// Every text table the manifest names, read in order through `read`. The
// "lang:" device is the language folder `Lang/<language>/` (mod first); files
// that cannot be read are skipped and named in `warnings`.
model::StringTable load_string_tables(const FileReader& read, const std::string& language,
                                      std::vector<std::string>* warnings = nullptr);

// The unit catalogue. `files` lists every visible file of the virtual file
// system (relative paths, any case); unit.xml files under Units/Vehicles/<service>/
// and Units/Personnel/<service>/ are read through `read` and sorted by folder
// name, as the original lists them. Specs/portraits.xml maps prototypes to units.
model::UnitCatalog load_unit_catalog(const std::vector<std::string>& files, const FileReader& read,
                                     std::vector<std::string>* warnings = nullptr, int mission_index = 0);

// A positive index selects the corresponding campaign roster. With no campaign
// section the free play entry remains available for compatibility with mods.
// `folder` and `service` are stored as given.
Result<model::UnitEntry> read_unit(ByteView data, const std::string& folder, model::Service service,
                                   bool vehicle, int mission_index = 0);

// Specs/portraits.xml into `catalog.portraits`.
Result<void> read_portraits(ByteView data, model::UnitCatalog& catalog);

// "rrggbb" or "rrggbb:aa" (hex), as the layouts write colours.
std::optional<model::UiColor> parse_ui_color(std::string_view text);

} // namespace oe::codec::legacy
