#pragma once
// Script data: a typed key-value store that mods keep on game objects, for the whole game or
// for a player (`namespace OEData`, docs/modding/openemery-api.md; lifetime and limits:
// docs/sim.md "Script data"). Part of the World: written only by commands (cmd::SetData,
// RemoveData, AddData, SetDataPrivate), read directly, and replicated to clients as a DataView
// without the server-only keys.

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::sim {

// Limits. A write beyond one is refused and changes nothing.
inline constexpr std::size_t kMaxDataKeys = 128;        // keys of one object
inline constexpr std::size_t kMaxDataGlobalKeys = 4096; // global keys
inline constexpr std::size_t kMaxDataPlayerKeys = 512;  // keys of one player
inline constexpr std::size_t kMaxDataKeyLength = 128;   // bytes
inline constexpr std::size_t kMaxDataKeyNames = 4096;   // different key names in a world
inline constexpr std::size_t kMaxDataString = 4096;     // bytes of a string value (commands' limit)
inline constexpr std::size_t kMaxDataValues = 100000;   // values in a world
// Values kept between games (OEProfile): per mod, and how many mods.
inline constexpr std::size_t kMaxDataProfileKeys = 512;
inline constexpr std::size_t kMaxProfileString = 1024; // bytes, valid UTF-8
inline constexpr std::size_t kMaxProfileMods = 64;
inline constexpr std::size_t kMaxProfileModId = 64; // bytes

// A mod's name made safe for a file name: ASCII letters lowered, anything but a-z, 0-9, '_', '-'
// and non-ASCII characters replaced by '_' (no separators, no dots), at most kMaxProfileModId
// bytes; a name Windows reserves ("con", "lpt1"...) gets a '_' in front; "mod" for an empty one.
std::string profile_mod_id(std::string_view name);

// What a value belongs to. The order is part of the encoded form: only append.
enum class DataScope : std::uint8_t {
    Object = 0,  // id: the ObjectId
    Global = 1,  // id: 0; one per game
    Player = 2,  // id: the PlayerId, 1..kMaxPlayerId
    Profile = 3, // id: 1-based mod of Simulation::profile_owner; kept between games, never replicated
    Area = 4,    // id: 1-based virtual object index in this map
};
inline constexpr std::uint8_t kDataScopeCount = 5;

struct DataOwner {
    DataScope scope = DataScope::Object;
    std::uint32_t id = 0;

    static DataOwner of(ObjectId object) { return {DataScope::Object, object.value}; }
    static DataOwner global() { return {DataScope::Global, 0}; }
    static DataOwner player(PlayerId id) { return {DataScope::Player, id.value}; }
    static DataOwner area(std::uint32_t id) { return {DataScope::Area, id}; }
    static DataOwner profile(std::uint32_t mod) { return {DataScope::Profile, mod}; }
    // Whether values can be written to it (an object's existence is checked apart).
    bool valid() const;
    auto operator<=>(const DataOwner&) const = default;
};

// How many keys an owner of the scope may hold.
std::size_t max_data_keys(DataScope scope);
// For logs: "#7", "global", "player 2".
std::string data_owner_text(DataOwner owner);

// The order is part of the encoded form: only append.
enum class DataType : std::uint8_t { Int, Float, Bool, String, Vector, Object };
inline constexpr std::uint8_t kDataTypeCount = 6;

// A value with its type. Only the member of the type counts; the others stay empty.
struct DataValue {
    DataType type = DataType::Int;
    std::int32_t integer = 0; // Int; Bool: 0 or 1
    float number = 0;         // Float
    Vec3 vector;              // Vector
    ObjectId object;          // Object: reads as none once the object is gone
    std::string text;         // String
    bool operator==(const DataValue&) const = default;
};

DataValue data_int(std::int32_t value);
DataValue data_float(float value);
DataValue data_bool(bool value);
DataValue data_string(std::string_view value);
DataValue data_vector(Vec3 value);
DataValue data_object(ObjectId value);
// Short text for logs and panels, e.g. "12", "\"abc\"", "(1, 2, 3)", "#7".
std::string data_text(const DataValue& value);

// One value as views read it (Snapshot::data).
struct DataEntry {
    DataOwner owner;
    std::uint32_t key = 0; // 1-based index into DataView::keys
    DataValue value;
    bool operator==(const DataEntry&) const = default;
};

// The store as a view sees it: never changed once shared.
struct DataView {
    std::vector<std::string> keys;  // the name of key k is keys[k - 1]; "" for server-only keys
    std::vector<DataEntry> entries; // without server-only keys, sorted by (owner, key)

    const std::string& key_name(std::uint32_t key) const; // "" if unknown
    // The entries of an owner: [first, last).
    std::pair<const DataEntry*, const DataEntry*> of(DataOwner owner) const;
    bool operator==(const DataView&) const = default;
};

// Why a write was refused.
enum class DataStatus : std::uint8_t {
    Ok,
    BadKey,        // empty or longer than kMaxDataKeyLength
    BadValue,      // a number that is not finite
    TooLong,       // a string longer than kMaxDataString
    TooManyKeys,   // max_data_keys() of the owner
    TooManyNames,  // kMaxDataKeyNames in the world
    TooManyValues, // kMaxDataValues in the world
    WrongType,     // AddData on a value that is not an int
    BadOwner,      // no such player, or a reserved scope
};
const char* data_status_text(DataStatus status);

// Hashing for lookup by string_view without a temporary string.
struct DataStringHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
};

// Strings of values, each kept once with a count of its uses. Id 0 is no string.
class DataStrings {
  public:
    std::uint32_t acquire(std::string_view text);
    void release(std::uint32_t id);
    const std::string& get(std::uint32_t id) const; // "" for unknown ids
    std::size_t size() const { return ids_.size(); }

  private:
    struct Entry {
        const std::string* text = nullptr; // the key in ids_
        std::uint32_t uses = 0;
    };
    std::unordered_map<std::string, std::uint32_t, DataStringHash, std::equal_to<>> ids_;
    std::vector<Entry> entries_; // id - 1
    std::vector<std::uint32_t> free_;
};

// Reads cost a hash lookup and a binary search and allocate nothing; a write allocates only
// when a key is new to the owner or a string is new to the world. Keys compare as bytes
// (case counts). Single-threaded, like the World.
class DataStore {
  public:
    // Whether set() or add() would be accepted, without changing anything.
    DataStatus check_set(DataOwner owner, std::string_view key, const DataValue& value) const;
    DataStatus check_add(DataOwner owner, std::string_view key) const;

    // Writes a value, replacing one of any type.
    DataStatus set(DataOwner owner, std::string_view key, const DataValue& value);
    // Adds to an int (a missing key counts as 0), saturating at the int range.
    DataStatus add(DataOwner owner, std::string_view key, std::int32_t delta);
    // False if there was no such value.
    bool remove(DataOwner owner, std::string_view key);
    // Drops every value of an owner (a deleted object).
    void erase(DataOwner owner);
    // Makes the key server-only: its values are never replicated. It stays so.
    DataStatus set_private(std::string_view key);
    bool is_private(std::string_view key) const;

    // Reads. All false or null for a missing key or a value of another type.
    bool has(DataOwner owner, std::string_view key) const { return find(owner, key) != nullptr; }
    // The value whatever its type; false if there is none.
    bool get(DataOwner owner, std::string_view key, DataValue& out) const;
    // The type of the value, or -1 if there is none.
    int type_of(DataOwner owner, std::string_view key) const;
    bool get_int(DataOwner owner, std::string_view key, std::int32_t& out) const;
    bool get_float(DataOwner owner, std::string_view key, float& out) const;
    bool get_bool(DataOwner owner, std::string_view key, bool& out) const;
    bool get_vector(DataOwner owner, std::string_view key, Vec3& out) const;
    bool get_object(DataOwner owner, std::string_view key, ObjectId& out) const;
    // Valid until the next write.
    const std::string* get_string(DataOwner owner, std::string_view key) const;

    // Number of values of an owner.
    std::size_t size(DataOwner owner) const;
    // Values in the whole world.
    std::size_t total() const { return total_; }
    // The owner's key names that start with `prefix` (server-only ones included), sorted.
    std::vector<std::string_view> keys(DataOwner owner, std::string_view prefix = {}) const;
    const DataStrings& strings() const { return strings_; }

    // What views see: the same pointer while nothing changed.
    const std::shared_ptr<const DataView>& view() const;

    // The key names, which are tags' names too (tags.hpp). Names are never freed.
    std::uint32_t key_id(std::string_view key) const; // 0: not known
    // The name of a key id, "" if unknown.
    std::string_view name_of_key(std::uint32_t id) const {
        return id >= 1 && id <= key_names_.size() ? std::string_view(*key_names_[id - 1]) : std::string_view();
    }
    std::uint32_t intern_key(std::string_view key);   // the caller checked the limits
    std::size_t key_count() const { return key_names_.size(); }
    bool is_private_id(std::uint32_t id) const { return id >= 1 && id <= private_.size() && private_[id - 1]; }
    // How many keys are server-only; it only grows.
    std::size_t private_count() const { return private_count_; }

  private:
    // A value in place; strings by id (the small-value form of DataValue).
    struct Slot {
        std::uint32_t key = 0;
        DataType type = DataType::Int;
        std::array<std::uint32_t, 3> bits{};
    };

    static std::uint64_t pack(DataOwner owner) {
        return (std::uint64_t{static_cast<std::uint8_t>(owner.scope)} << 32) | owner.id;
    }
    const Slot* find(DataOwner owner, std::string_view key) const;
    const Slot* find(DataOwner owner, std::string_view key, DataType type) const;
    DataStatus check_room(DataOwner owner, std::string_view key) const;
    // The slot of the key, made (as an int 0) if the owner lacks it.
    Slot& slot_for(DataOwner owner, std::uint32_t key);
    void release(const Slot& slot);
    DataValue value_of(const Slot& slot) const;

    std::unordered_map<std::uint64_t, std::vector<Slot>> owners_; // slots sorted by key
    std::unordered_map<std::string, std::uint32_t, DataStringHash, std::equal_to<>> key_ids_;
    std::vector<const std::string*> key_names_; // id - 1, the keys of key_ids_
    std::vector<bool> private_;                 // id - 1
    std::size_t private_count_ = 0;
    DataStrings strings_;
    std::size_t total_ = 0;
    mutable std::shared_ptr<const DataView> view_; // null: stale
};

} // namespace oe::sim
