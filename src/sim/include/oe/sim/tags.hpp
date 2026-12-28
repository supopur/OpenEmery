#pragma once
// Tags: names mods put on objects to find them again (`namespace OETags`,
// docs/modding/openemery-api.md; lifetime and limits: docs/sim.md "Tags"). Part of the World:
// written only by commands (cmd::AddTag, RemoveTag), read directly, and replicated to clients
// as a TagView. A tag's name is one of the script data's key names (data.hpp), so its id is
// small and a name is kept once; a key made server-only hides its tag too.

#include "oe/sim/data.hpp"
#include "oe/sim/ids.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::sim {

// Limits. A write beyond one is refused and changes nothing.
inline constexpr std::size_t kMaxTagsPerObject = 32;
inline constexpr std::size_t kMaxTaggings = 100000; // (object, tag) pairs in a world

// 1 to kMaxDataKeyLength bytes, no comma (lists of tags are separated by it) and no space or
// tab at either end. Case counts.
bool valid_tag(std::string_view tag);

// Why a tag was refused.
enum class TagStatus : std::uint8_t {
    Ok,
    BadTag,       // not valid_tag()
    NoObject,     // there is no such object
    TooManyTags,  // kMaxTagsPerObject
    TooManyNames, // kMaxDataKeyNames in the world, shared with data keys
    TooMany,      // kMaxTaggings in the world
};
const char* tag_status_text(TagStatus status);

// One tag of one object, as views read it (Snapshot::tags).
struct TagEntry {
    ObjectId object;
    std::uint32_t tag = 0; // a key of the snapshot's DataView
    auto operator<=>(const TagEntry&) const = default;
};

// The tags as a view sees them: never changed once shared.
struct TagView {
    std::vector<TagEntry> entries; // sorted, without server-only tags
    // The entries of an object: [first, last).
    std::pair<const TagEntry*, const TagEntry*> of(ObjectId object) const;
    bool operator==(const TagView&) const = default;
};

// Which object has which tag, both ways. Tags are key ids; World turns names into them and
// checks the limits. Adding, removing and asking cost a hash lookup and a search of the
// object's few tags; listing a tag's objects costs only those.
class TagStore {
  public:
    // False if the object had the tag already.
    bool add(ObjectId object, std::uint32_t tag);
    // False if it did not have it.
    bool remove(ObjectId object, std::uint32_t tag);
    // Drops every tag of an object (a deleted one).
    void erase(ObjectId object);

    bool has(ObjectId object, std::uint32_t tag) const;
    // How many tags the object has.
    std::size_t size(ObjectId object) const;
    // The object's tags (name ids), sorted by id.
    std::vector<std::uint32_t> of(ObjectId object) const;
    // The objects with the tag, in no particular order; valid until the next write.
    std::span<const ObjectId> with(std::uint32_t tag) const;
    // (object, tag) pairs in the whole world.
    std::size_t total() const { return total_; }

    // What views see: the same pointer while nothing changed. `keys` says which names are
    // server-only.
    const std::shared_ptr<const TagView>& view(const DataStore& keys) const;

  private:
    struct Ref {
        std::uint32_t tag = 0;
        std::uint32_t at = 0; // where the object is in the tag's set
    };
    void take_out(std::uint32_t tag, std::uint32_t at);

    std::unordered_map<std::uint32_t, std::vector<Ref>> objects_;   // by object id; sorted by tag
    std::unordered_map<std::uint32_t, std::vector<ObjectId>> sets_; // by tag
    std::size_t total_ = 0;
    std::uint64_t revision_ = 0;
    mutable std::shared_ptr<const TagView> view_;
    mutable std::uint64_t view_revision_ = 0;
    mutable std::size_t view_private_ = 0;
};

} // namespace oe::sim
