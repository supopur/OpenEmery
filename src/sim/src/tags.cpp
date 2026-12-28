// Tags (oe/sim/tags.hpp): the store, the World's side of it and the commands that write it.
#include "oe/sim/tags.hpp"

#include "oe/sim/simulation.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <string>

namespace oe::sim {

bool valid_tag(std::string_view tag) {
    const auto blank = [](char c) { return c == ' ' || c == '\t'; };
    return !tag.empty() && tag.size() <= kMaxDataKeyLength && tag.find(',') == std::string_view::npos &&
           !blank(tag.front()) && !blank(tag.back());
}

const char* tag_status_text(TagStatus status) {
    switch (status) {
    case TagStatus::Ok:
        return "ok";
    case TagStatus::BadTag:
        return "a tag is 1 to 128 bytes, without commas or spaces at the ends";
    case TagStatus::NoObject:
        return "no such object";
    case TagStatus::TooManyTags:
        return "too many tags on the object (32)";
    case TagStatus::TooManyNames:
        return "the world has 4096 different keys and tags already";
    case TagStatus::TooMany:
        return "the world holds 100000 tags already";
    }
    return "unknown";
}

std::pair<const TagEntry*, const TagEntry*> TagView::of(ObjectId object) const {
    const auto first = std::lower_bound(entries.begin(), entries.end(), object,
                                        [](const TagEntry& e, ObjectId o) { return e.object < o; });
    const auto last = std::upper_bound(first, entries.end(), object,
                                       [](ObjectId o, const TagEntry& e) { return o < e.object; });
    const TagEntry* base = entries.data();
    return {base + (first - entries.begin()), base + (last - entries.begin())};
}

// --- The store ----------------------------------------------------------------------

bool TagStore::add(ObjectId object, std::uint32_t tag) {
    if (!object || tag == 0) {
        return false;
    }
    std::vector<Ref>& refs = objects_[object.value];
    const auto at = std::lower_bound(refs.begin(), refs.end(), tag,
                                     [](const Ref& r, std::uint32_t t) { return r.tag < t; });
    if (at != refs.end() && at->tag == tag) {
        return false;
    }
    std::vector<ObjectId>& set = sets_[tag];
    refs.insert(at, {tag, static_cast<std::uint32_t>(set.size())});
    set.push_back(object);
    ++total_;
    ++revision_;
    return true;
}

// Takes the object at `at` out of the tag's set: the last one moves there.
void TagStore::take_out(std::uint32_t tag, std::uint32_t at) {
    std::vector<ObjectId>& set = sets_[tag];
    if (at + 1 != set.size()) {
        set[at] = set.back();
        for (Ref& r : objects_[set[at].value]) {
            if (r.tag == tag) {
                r.at = at;
            }
        }
    }
    set.pop_back();
}

bool TagStore::remove(ObjectId object, std::uint32_t tag) {
    const auto it = objects_.find(object.value);
    if (it == objects_.end()) {
        return false;
    }
    std::vector<Ref>& refs = it->second;
    const auto at = std::lower_bound(refs.begin(), refs.end(), tag,
                                     [](const Ref& r, std::uint32_t t) { return r.tag < t; });
    if (at == refs.end() || at->tag != tag) {
        return false;
    }
    const std::uint32_t in_set = at->at;
    refs.erase(at);
    take_out(tag, in_set);
    if (refs.empty()) {
        objects_.erase(object.value);
    }
    --total_;
    ++revision_;
    return true;
}

void TagStore::erase(ObjectId object) {
    const auto it = objects_.find(object.value);
    if (it == objects_.end()) {
        return;
    }
    const std::vector<Ref> refs = std::move(it->second);
    objects_.erase(it);
    for (const Ref& r : refs) {
        take_out(r.tag, r.at);
    }
    total_ -= refs.size();
    ++revision_;
}

bool TagStore::has(ObjectId object, std::uint32_t tag) const {
    const auto it = objects_.find(object.value);
    if (it == objects_.end()) {
        return false;
    }
    const auto at = std::lower_bound(it->second.begin(), it->second.end(), tag,
                                     [](const Ref& r, std::uint32_t t) { return r.tag < t; });
    return at != it->second.end() && at->tag == tag;
}

std::size_t TagStore::size(ObjectId object) const {
    const auto it = objects_.find(object.value);
    return it == objects_.end() ? 0 : it->second.size();
}

std::vector<std::uint32_t> TagStore::of(ObjectId object) const {
    std::vector<std::uint32_t> out;
    if (const auto it = objects_.find(object.value); it != objects_.end()) {
        out.reserve(it->second.size());
        for (const Ref& ref : it->second) {
            out.push_back(ref.tag);
        }
    }
    return out;
}

std::span<const ObjectId> TagStore::with(std::uint32_t tag) const {
    const auto it = sets_.find(tag);
    return it == sets_.end() ? std::span<const ObjectId>{} : std::span<const ObjectId>{it->second};
}

const std::shared_ptr<const TagView>& TagStore::view(const DataStore& keys) const {
    if (view_ && view_revision_ == revision_ && view_private_ == keys.private_count()) {
        return view_;
    }
    std::vector<std::uint32_t> objects;
    objects.reserve(objects_.size());
    for (const auto& [object, refs] : objects_) {
        objects.push_back(object);
    }
    std::sort(objects.begin(), objects.end());
    auto made = std::make_shared<TagView>();
    made->entries.reserve(total_);
    for (const std::uint32_t object : objects) {
        for (const Ref& r : objects_.at(object)) {
            if (!keys.is_private_id(r.tag)) {
                made->entries.push_back({ObjectId{object}, r.tag});
            }
        }
    }
    view_ = std::move(made);
    view_revision_ = revision_;
    view_private_ = keys.private_count();
    return view_;
}

// --- In the World ---------------------------------------------------------------------

TagStatus World::check_tag(ObjectId object, std::string_view tag) const {
    if (!valid_tag(tag)) {
        return TagStatus::BadTag;
    }
    if (!exists(object)) {
        return TagStatus::NoObject;
    }
    const std::uint32_t id = data_.key_id(tag);
    if (id != 0 && tags_.has(object, id)) {
        return TagStatus::Ok;
    }
    if (id == 0 && data_.key_count() >= kMaxDataKeyNames) {
        return TagStatus::TooManyNames;
    }
    if (tags_.size(object) >= kMaxTagsPerObject) {
        return TagStatus::TooManyTags;
    }
    return tags_.total() >= kMaxTaggings ? TagStatus::TooMany : TagStatus::Ok;
}

TagStatus World::add_tag(ObjectId object, std::string_view tag) {
    const TagStatus status = check_tag(object, tag);
    if (status == TagStatus::Ok) {
        tags_.add(object, data_.intern_key(tag));
    }
    return status;
}

bool World::remove_tag(ObjectId object, std::string_view tag) {
    return tags_.remove(object, data_.key_id(tag));
}

bool World::has_tag(ObjectId object, std::string_view tag) const {
    return tags_.has(object, data_.key_id(tag));
}

// --- Commands -------------------------------------------------------------------------

bool Simulation::apply_tags(const CommandMessage& msg) {
    const auto reject = [&](std::string why) {
        rejection_ = why;
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 std::move(why)});
    };
    const auto* add = msg.command.get_if<cmd::AddTag>();
    const auto* remove = msg.command.get_if<cmd::RemoveTag>();
    if (!add && !remove) {
        return false;
    }
    if (msg.issuer != kSystemPlayer) {
        reject("only the game may do this");
    } else if (add) {
        if (const TagStatus status = world_.add_tag(add->object, add->tag); status != TagStatus::Ok) {
            reject("tag '" + add->tag + "': " + tag_status_text(status));
        }
    } else if (!world_.exists(remove->object)) {
        reject("no such object");
    } else {
        world_.remove_tag(remove->object, remove->tag);
    }
    return true;
}

} // namespace oe::sim
