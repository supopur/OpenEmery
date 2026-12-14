#include "oe/codec/legacy/terrain_types.hpp"

#include "oe/codec/legacy/xml.hpp"

#include <string_view>

namespace oe::codec::legacy {
namespace {

// Element names in terrain.xml, in MoverClass order.
constexpr std::string_view kClassNames[] = {"anything", "car",    "truck",       "offroad",      "track",
                                            "boat",     "ship",   "diver",       "airplane",     "civilian",
                                            "squad",    "squadcar", "helilanding", "animal", "virtualfloor",
                                            "traffic"};
static_assert(std::size(kClassNames) == model::kMoverClassCount);

bool equal_ci(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto l = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        if (l(a[i]) != l(b[i])) {
            return false;
        }
    }
    return true;
}

} // namespace

Result<model::TerrainTypes> read_terrain_types(ByteView data) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const model::PropertyNode* root = nullptr;
    for (const auto& n : doc->root.children) {
        if (equal_ci(n.name, "terrains")) {
            root = &n;
            break;
        }
    }
    if (!root) {
        return make_error("no <terrains> element");
    }
    model::TerrainTypes out;
    for (const auto& t : root->children) {
        if (!equal_ci(t.name, "terrain")) {
            continue;
        }
        model::TerrainType type;
        type.name = t.get_string("name").value_or("");
        for (const auto& c : t.children) {
            for (std::size_t k = 0; k < model::kMoverClassCount; ++k) {
                if (equal_ci(c.name, kClassNames[k])) {
                    if (auto v = c.get_float("value")) {
                        type.speed[k] = *v;
                    }
                }
            }
        }
        out.types.push_back(std::move(type));
    }
    return out;
}

} // namespace oe::codec::legacy
