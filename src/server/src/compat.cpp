#include "oe/server/compat.hpp"

#include "oe/codec/native/compat.hpp"

#include <string_view>

namespace oe::server {

model::CompatRules load_compat(const vfs::Vfs& vfs, const std::function<void(const std::string&)>& log) {
    model::CompatRules rules = codec::native::built_in_compat();
    const std::string name(codec::native::kCompatFile);
    // Every mod's file, lowest first: each lies over what is below it.
    for (const vfs::LayerFile& layer : vfs.read_layers(name)) {
        const std::string where = layer.folder + "/" + name;
        if (!layer.data) {
            log("warning: " + where + ": " + layer.data.error().message);
            continue;
        }
        const std::string_view text(reinterpret_cast<const char*>(layer.data->data()), layer.data->size());
        const auto warnings = codec::native::apply_compat(text, rules);
        if (!warnings) {
            log("warning: " + where + " is skipped: " + warnings.error().message);
            continue;
        }
        for (const std::string& warning : *warnings) {
            log("warning: " + where + ": " + warning);
        }
    }
    return rules;
}

} // namespace oe::server
