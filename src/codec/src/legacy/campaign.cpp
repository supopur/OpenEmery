#include "oe/codec/campaign.hpp"
#include "oe/codec/legacy/campaign.hpp"

#include "oe/codec/legacy/xml.hpp"

#include <algorithm>
#include <string_view>

namespace oe::model {
namespace {

std::string map_key(std::string_view path) {
    if (const auto colon = path.find(':'); colon != std::string_view::npos) {
        path.remove_prefix(colon + 1);
    }
    std::string out(path);
    for (char& c : out) {
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

} // namespace

const CampaignMission* Campaign::find_by_map(const std::string& map) const {
    const std::string key = map_key(map);
    const auto it = std::find_if(missions.begin(), missions.end(),
                                 [&](const CampaignMission& m) { return map_key(m.map) == key; });
    return it == missions.end() ? nullptr : &*it;
}

} // namespace oe::model

namespace oe::codec::legacy {
namespace {

// The campaign's <mission> and <tutorial> elements, wherever they are nested.
void collect(const model::PropertyNode& node, model::Campaign& out) {
    if (node.name == "mission" || node.name == "tutorial") {
        model::CampaignMission m;
        m.name = node.get_string("name").value_or("");
        m.map = node.get_string("map").value_or("");
        m.script = node.get_string("script").value_or("");
        m.index = node.get_int("index").value_or(0);
        m.order = node.get_int("order").value_or(0);
        m.budget = node.get_int("budget").value_or(0);
        m.briefing_video = node.get_string("video").value_or("");
        m.tutorial = node.name == "tutorial" || node.get_int("tutorial").value_or(0) == 1;
        m.finale = node.get_int("final").value_or(0) == 1;
        if (node.get_int("transevac").value_or(0) == 1)
            m.deployment_budget = node.get_int("transevacBudget").value_or(0);
        if (!m.map.empty() && !m.script.empty()) {
            out.missions.push_back(std::move(m));
        }
    }
    for (const auto& child : node.children) {
        collect(child, out);
    }
}

} // namespace

Result<model::Campaign> read_campaign(ByteView data) {
    const auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    model::Campaign out;
    collect(doc->root, out);
    if (out.missions.empty()) {
        return make_error("no <mission> with a map and a script");
    }
    return out;
}

} // namespace oe::codec::legacy

namespace oe::codec {

Result<std::optional<model::Campaign>> load_campaign(
    const std::function<Result<Bytes>(std::string_view)>& read) {
    const auto bytes = read("Specs/campaign.xml");
    if (!bytes) return std::optional<model::Campaign>{};
    auto campaign = legacy::read_campaign(*bytes);
    if (!campaign) return make_error("Specs/campaign.xml: " + campaign.error().message);
    return std::optional<model::Campaign>{std::move(*campaign)};
}

} // namespace oe::codec
