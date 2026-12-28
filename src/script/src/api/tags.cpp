// OpenEmery OETags namespace (api/openemery/tags.json): names on game objects, to find them
// again (docs/modding/openemery-api.md, docs/sim.md "Tags").
//
// Reads look at the world's tags directly; Add and Remove are commands, applied at once like
// every script change. A null or deleted object is ignored. Hidden objects have tags and are
// found by them.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/sim/tags.hpp"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {

using Severity = oe::script::ScriptMessage::Severity;

// Bad mods make tags without end; after this many messages the tags stay silent.
constexpr std::size_t kMaxReported = 1024;

// Writes to the running script's messages, once for each text.
void report_refused(std::string_view tag, const char* why) {
    static const sim::Simulation* reported_for = nullptr;
    static std::unordered_set<std::string> reported;
    if (reported_for != bridge::simulation()) {
        reported_for = bridge::simulation();
        reported.clear();
    }
    if (reported.size() >= kMaxReported) {
        return;
    }
    std::string text = "OETags: '";
    text += tag.substr(0, sim::kMaxDataKeyLength);
    text += "': ";
    text += why;
    if (reported.insert(text).second) {
        oe::script::detail::script_output(Severity::Warning, std::move(text));
    }
}

sim::ObjectId object_of(const GameObject* object) {
    return object && bridge::valid_ptr(object) ? bridge::as_object(*object) : sim::kNoObject;
}

// The objects with a tag, in no particular order; none for a tag nobody has been given.
std::span<const sim::ObjectId> tagged(const char* tag) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !tag) {
        return {};
    }
    return s->world().tags().with(s->world().data().key_id(tag));
}

// Oldest object first, so that a list does not depend on the order tags came and went.
GameObjectList list_of(std::vector<sim::ObjectId> found) {
    std::sort(found.begin(), found.end());
    std::vector<bridge::HandleItem> items;
    items.reserve(found.size());
    for (const sim::ObjectId id : found) {
        items.push_back({bridge::kObject, id.value});
    }
    GameObjectList out;
    std::tie(out.oe_list_id_, out.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return out;
}

// The tags of "a, b, c": blanks around each and empty entries are left out.
std::vector<std::string_view> split_tags(std::string_view list) {
    std::vector<std::string_view> out;
    while (!list.empty() && out.size() <= sim::kMaxTagsPerObject) {
        const std::size_t comma = list.find(',');
        std::string_view one = list.substr(0, comma);
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
        const std::size_t first = one.find_first_not_of(" \t");
        if (first == std::string_view::npos) {
            continue;
        }
        one = one.substr(first, one.find_last_not_of(" \t") - first + 1);
        out.push_back(one);
    }
    return out;
}

} // namespace

namespace OETags {

// True when the object has the tag afterwards.
bool Add(GameObject* o, const char* tag) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = object_of(o);
    if (!s || !id || !tag) {
        return false;
    }
    if (const sim::TagStatus status = s->world().check_tag(id, tag); status != sim::TagStatus::Ok) {
        report_refused(tag, sim::tag_status_text(status));
        return false;
    }
    return s->world().has_tag(id, tag) || bridge::try_execute(sim::cmd::AddTag{id, tag});
}

// True when there was such a tag to take off.
bool Remove(GameObject* o, const char* tag) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = object_of(o);
    return s && id && tag && s->world().has_tag(id, tag) &&
           bridge::try_execute(sim::cmd::RemoveTag{id, tag});
}

bool Has(GameObject* o, const char* tag) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = object_of(o);
    return s && id && tag && s->world().has_tag(id, tag);
}

GameObjectList Find(const char* tag) {
    const auto found = tagged(tag);
    return list_of({found.begin(), found.end()});
}

GameObject* FindFirst(const char* tag) {
    const auto found = tagged(tag);
    return bridge::borrow_game_object(found.empty() ? sim::kNoObject
                                                    : *std::min_element(found.begin(), found.end()));
}

int Count(const char* tag) {
    return static_cast<int>(std::min<std::size_t>(tagged(tag).size(), INT_MAX));
}

GameObjectList FindAll(const char* tags_csv) {
    std::vector<sim::ObjectId> found;
    const sim::Simulation* s = bridge::simulation();
    const std::vector<std::string_view> names =
        tags_csv ? split_tags(tags_csv) : std::vector<std::string_view>{};
    // More tags than an object can have find nothing.
    if (s && !names.empty() && names.size() <= sim::kMaxTagsPerObject) {
        const sim::TagStore& tags = s->world().tags();
        std::vector<std::uint32_t> ids;
        ids.reserve(names.size());
        for (const std::string_view name : names) {
            ids.push_back(s->world().data().key_id(name));
        }
        // Walk the rarest tag's objects and ask them for the others.
        const std::uint32_t rarest =
            *std::min_element(ids.begin(), ids.end(), [&](std::uint32_t a, std::uint32_t b) {
                return tags.with(a).size() < tags.with(b).size();
            });
        for (const sim::ObjectId id : tags.with(rarest)) {
            if (std::all_of(ids.begin(), ids.end(), [&](std::uint32_t tag) { return tags.has(id, tag); })) {
                found.push_back(id);
            }
        }
    }
    return list_of(std::move(found));
}

int TagCount(GameObject* o) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = object_of(o);
    return s && id ? static_cast<int>(s->world().tags().size(id)) : 0;
}

// The object's tags in alphabetical order.
const char* GetTag(GameObject* o, int index) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = object_of(o);
    std::vector<std::string_view> names;
    if (s && id) {
        for (const std::uint32_t tag : s->world().tags().of(id)) {
            names.push_back(s->world().data().name_of_key(tag));
        }
        std::sort(names.begin(), names.end());
    }
    const bool there = index >= 0 && static_cast<std::size_t>(index) < names.size();
    return bridge::intern_name(there ? names[index] : std::string_view());
}

} // namespace OETags
} // namespace oe::legacy_api
