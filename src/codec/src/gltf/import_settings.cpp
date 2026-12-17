#include "oe/codec/gltf/gltf.hpp"

#include "oe/codec/native/toml.hpp"

#include <cmath>

namespace oe::codec::gltf {

Result<ImportSettings> parse_import_settings(std::string_view text) {
    auto table = native::parse_toml(text);
    if (!table) {
        return table.error();
    }
    ImportSettings out;
    if (const native::Value* v = table->find("scale")) {
        double scale = 0;
        if (const auto* d = std::get_if<double>(&v->data)) {
            scale = *d;
        } else if (const auto* i = std::get_if<std::int64_t>(&v->data)) {
            scale = static_cast<double>(*i);
        } else {
            return make_error("scale must be a number");
        }
        if (!std::isfinite(scale) || scale <= 0 || scale > 1e6) {
            return make_error("scale must be above 0 and at most 1000000");
        }
        out.scale = static_cast<float>(scale);
    }
    if (const native::Value* v = table->find("up")) {
        const auto* s = std::get_if<std::string>(&v->data);
        if (!s || (*s != "y" && *s != "z")) {
            return make_error("up must be \"y\" or \"z\"");
        }
        out.y_up = *s == "y";
    }
    return out;
}

std::string write_import_settings(const ImportSettings& settings) {
    native::Table t;
    t.set("schema", 1);
    t.set("kind", "import");
    t.set("scale", static_cast<double>(settings.scale));
    t.set("up", settings.y_up ? "y" : "z");
    return native::write_toml(t);
}

} // namespace oe::codec::gltf
