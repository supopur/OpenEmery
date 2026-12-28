// Script data (oe/sim/data.hpp): the store, and the commands that write it.
#include "oe/sim/data.hpp"

#include "oe/core/text.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>

namespace oe::sim {
namespace {

bool finite(const DataValue& v) {
    if (v.type == DataType::Float) {
        return std::isfinite(v.number);
    }
    if (v.type == DataType::Vector) {
        return std::isfinite(v.vector.x) && std::isfinite(v.vector.y) && std::isfinite(v.vector.z);
    }
    return true;
}

std::uint32_t to_bits(float f) {
    return std::bit_cast<std::uint32_t>(f);
}

float to_float(std::uint32_t bits) {
    return std::bit_cast<float>(bits);
}

} // namespace

bool DataOwner::valid() const {
    switch (scope) {
    case DataScope::Object:
    case DataScope::Area:
        return id != 0;
    case DataScope::Global:
        return id == 0;
    case DataScope::Player:
        return id >= 1 && id <= kMaxPlayerId;
    case DataScope::Profile:
        return id >= 1 && id <= kMaxProfileMods;
    }
    return false;
}

std::size_t max_data_keys(DataScope scope) {
    switch (scope) {
    case DataScope::Object:
    case DataScope::Area:
        return kMaxDataKeys;
    case DataScope::Global:
        return kMaxDataGlobalKeys;
    case DataScope::Player:
        return kMaxDataPlayerKeys;
    case DataScope::Profile:
        return kMaxDataProfileKeys;
    }
    return 0;
}

std::string data_owner_text(DataOwner owner) {
    switch (owner.scope) {
    case DataScope::Object:
        return "#" + std::to_string(owner.id);
    case DataScope::Area:
        return "area " + std::to_string(owner.id);
    case DataScope::Global:
        return "global";
    case DataScope::Player:
        return "player " + std::to_string(owner.id);
    case DataScope::Profile:
        return "profile " + std::to_string(owner.id);
    }
    return "unknown owner";
}

DataValue data_int(std::int32_t value) {
    DataValue v;
    v.integer = value;
    return v;
}

DataValue data_float(float value) {
    DataValue v;
    v.type = DataType::Float;
    v.number = value;
    return v;
}

DataValue data_bool(bool value) {
    DataValue v;
    v.type = DataType::Bool;
    v.integer = value ? 1 : 0;
    return v;
}

DataValue data_string(std::string_view value) {
    DataValue v;
    v.type = DataType::String;
    v.text = value;
    return v;
}

DataValue data_vector(Vec3 value) {
    DataValue v;
    v.type = DataType::Vector;
    v.vector = value;
    return v;
}

DataValue data_object(ObjectId value) {
    DataValue v;
    v.type = DataType::Object;
    v.object = value;
    return v;
}

std::string data_text(const DataValue& value) {
    char buf[96];
    switch (value.type) {
    case DataType::Int:
        return std::to_string(value.integer);
    case DataType::Float:
        std::snprintf(buf, sizeof buf, "%g", static_cast<double>(value.number));
        return buf;
    case DataType::Bool:
        return value.integer != 0 ? "true" : "false";
    case DataType::String:
        return "\"" + value.text + "\"";
    case DataType::Vector:
        std::snprintf(buf, sizeof buf, "(%g, %g, %g)", static_cast<double>(value.vector.x),
                      static_cast<double>(value.vector.y), static_cast<double>(value.vector.z));
        return buf;
    case DataType::Object:
        return "#" + std::to_string(value.object.value);
    }
    return {};
}

const char* data_status_text(DataStatus status) {
    switch (status) {
    case DataStatus::Ok:
        return "ok";
    case DataStatus::BadKey:
        return "the key is empty or longer than 128 bytes";
    case DataStatus::BadValue:
        return "the number is not finite";
    case DataStatus::TooLong:
        return "the string is longer than 4096 bytes";
    case DataStatus::TooManyKeys:
        return "too many keys (128 on an object, 4096 global, 512 for a player)";
    case DataStatus::TooManyNames:
        return "the world has 4096 different keys already";
    case DataStatus::TooManyValues:
        return "the world holds 100000 values already";
    case DataStatus::WrongType:
        return "the value is not an int";
    case DataStatus::BadOwner:
        return "there is no such player";
    }
    return "unknown";
}

const std::string& DataView::key_name(std::uint32_t key) const {
    static const std::string kNone;
    return key >= 1 && key <= keys.size() ? keys[key - 1] : kNone;
}

std::pair<const DataEntry*, const DataEntry*> DataView::of(DataOwner owner) const {
    const auto first = std::lower_bound(entries.begin(), entries.end(), owner,
                                        [](const DataEntry& e, DataOwner o) { return e.owner < o; });
    const auto last = std::upper_bound(first, entries.end(), owner,
                                       [](DataOwner o, const DataEntry& e) { return o < e.owner; });
    const DataEntry* base = entries.data();
    return {base + (first - entries.begin()), base + (last - entries.begin())};
}

std::string profile_mod_id(std::string_view name) {
    std::string out;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (u >= 'A' && u <= 'Z') {
            out += static_cast<char>(u - 'A' + 'a');
        } else if ((u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || u == '_' || u == '-' || u >= 0x80) {
            out += c;
        } else {
            out += '_';
        }
    }
    if (!oe::text::is_valid_utf8(out)) {
        for (char& c : out) {
            if (static_cast<unsigned char>(c) >= 0x80) c = '_';
        }
    }
    if (out.size() > kMaxProfileModId) {
        std::size_t n = kMaxProfileModId;
        while (n > 0 && (static_cast<unsigned char>(out[n]) & 0xC0) == 0x80) {
            --n;
        }
        out.resize(n);
    }
    const bool numbered = out.size() == 4 && (out.starts_with("com") || out.starts_with("lpt")) &&
                          out[3] >= '0' && out[3] <= '9';
    if (numbered || out == "con" || out == "prn" || out == "aux" || out == "nul") {
        out.insert(out.begin(), '_');
    }
    return out.empty() ? std::string("mod") : out;
}

// --- Strings ------------------------------------------------------------------------

std::uint32_t DataStrings::acquire(std::string_view text) {
    auto it = ids_.find(text);
    if (it == ids_.end()) {
        std::uint32_t id = 0;
        if (free_.empty()) {
            entries_.emplace_back();
            id = static_cast<std::uint32_t>(entries_.size());
        } else {
            id = free_.back();
            free_.pop_back();
        }
        it = ids_.emplace(std::string(text), id).first;
        entries_[id - 1] = {&it->first, 0};
    }
    ++entries_[it->second - 1].uses;
    return it->second;
}

void DataStrings::release(std::uint32_t id) {
    if (id == 0 || id > entries_.size() || entries_[id - 1].uses == 0) {
        return;
    }
    Entry& e = entries_[id - 1];
    if (--e.uses == 0) {
        ids_.erase(ids_.find(*e.text));
        e.text = nullptr;
        free_.push_back(id);
    }
}

const std::string& DataStrings::get(std::uint32_t id) const {
    static const std::string kNone;
    return id >= 1 && id <= entries_.size() && entries_[id - 1].text ? *entries_[id - 1].text : kNone;
}

// --- The store ----------------------------------------------------------------------

std::uint32_t DataStore::key_id(std::string_view key) const {
    const auto it = key_ids_.find(key);
    return it == key_ids_.end() ? 0 : it->second;
}

std::uint32_t DataStore::intern_key(std::string_view key) {
    if (const std::uint32_t id = key_id(key)) {
        return id;
    }
    const auto id = static_cast<std::uint32_t>(key_names_.size() + 1);
    const auto it = key_ids_.emplace(std::string(key), id).first;
    key_names_.push_back(&it->first);
    private_.push_back(false);
    view_.reset();
    return id;
}

const DataStore::Slot* DataStore::find(DataOwner owner, std::string_view key) const {
    const std::uint32_t id = key_id(key);
    if (id == 0) {
        return nullptr;
    }
    const auto it = owners_.find(pack(owner));
    if (it == owners_.end()) {
        return nullptr;
    }
    const auto slot = std::lower_bound(it->second.begin(), it->second.end(), id,
                                       [](const Slot& s, std::uint32_t k) { return s.key < k; });
    return slot != it->second.end() && slot->key == id ? &*slot : nullptr;
}

const DataStore::Slot* DataStore::find(DataOwner owner, std::string_view key, DataType type) const {
    const Slot* s = find(owner, key);
    return s && s->type == type ? s : nullptr;
}

DataStatus DataStore::check_room(DataOwner owner, std::string_view key) const {
    if (!owner.valid()) {
        return DataStatus::BadOwner;
    }
    if (key.empty() || key.size() > kMaxDataKeyLength) {
        return DataStatus::BadKey;
    }
    if (find(owner, key)) {
        return DataStatus::Ok;
    }
    if (key_id(key) == 0 && key_names_.size() >= kMaxDataKeyNames) {
        return DataStatus::TooManyNames;
    }
    if (size(owner) >= max_data_keys(owner.scope)) {
        return DataStatus::TooManyKeys;
    }
    return total_ >= kMaxDataValues ? DataStatus::TooManyValues : DataStatus::Ok;
}

DataStatus DataStore::check_set(DataOwner owner, std::string_view key, const DataValue& value) const {
    if (!finite(value)) {
        return DataStatus::BadValue;
    }
    if (value.type == DataType::String && value.text.size() > kMaxDataString) {
        return DataStatus::TooLong;
    }
    // Kept in a text file: plain values only, short, and valid UTF-8.
    if (owner.scope == DataScope::Profile) {
        if (value.type == DataType::Vector || value.type == DataType::Object) {
            return DataStatus::BadValue;
        }
        if (value.type == DataType::String) {
            if (value.text.size() > kMaxProfileString) {
                return DataStatus::TooLong;
            }
            if (!oe::text::is_valid_utf8(value.text)) {
                return DataStatus::BadValue;
            }
        }
        if (!oe::text::is_valid_utf8(key)) {
            return DataStatus::BadKey;
        }
    }
    return check_room(owner, key);
}

DataStatus DataStore::check_add(DataOwner owner, std::string_view key) const {
    if (const Slot* s = find(owner, key); s && s->type != DataType::Int) {
        return DataStatus::WrongType;
    }
    return check_room(owner, key);
}

DataStore::Slot& DataStore::slot_for(DataOwner owner, std::uint32_t key) {
    std::vector<Slot>& slots = owners_[pack(owner)];
    auto it = std::lower_bound(slots.begin(), slots.end(), key,
                               [](const Slot& s, std::uint32_t k) { return s.key < k; });
    if (it == slots.end() || it->key != key) {
        Slot s;
        s.key = key;
        it = slots.insert(it, s);
        ++total_;
        view_.reset();
    }
    return *it;
}

void DataStore::release(const Slot& slot) {
    if (slot.type == DataType::String) {
        strings_.release(slot.bits[0]);
    }
}

DataStatus DataStore::set(DataOwner owner, std::string_view key, const DataValue& value) {
    const DataStatus status = check_set(owner, key, value);
    if (status != DataStatus::Ok) {
        return status;
    }
    std::array<std::uint32_t, 3> bits{};
    switch (value.type) {
    case DataType::Int:
        bits[0] = static_cast<std::uint32_t>(value.integer);
        break;
    case DataType::Bool:
        bits[0] = value.integer != 0 ? 1u : 0u;
        break;
    case DataType::Float:
        bits[0] = to_bits(value.number);
        break;
    case DataType::String:
        bits[0] = strings_.acquire(value.text);
        break;
    case DataType::Vector:
        bits = {to_bits(value.vector.x), to_bits(value.vector.y), to_bits(value.vector.z)};
        break;
    case DataType::Object:
        bits[0] = value.object.value;
        break;
    }
    Slot& s = slot_for(owner, intern_key(key));
    if (s.type == value.type && s.bits == bits) {
        release(s); // the string was acquired again
        return DataStatus::Ok;
    }
    release(s);
    s.type = value.type;
    s.bits = bits;
    view_.reset();
    return DataStatus::Ok;
}

DataStatus DataStore::add(DataOwner owner, std::string_view key, std::int32_t delta) {
    const DataStatus status = check_add(owner, key);
    if (status != DataStatus::Ok) {
        return status;
    }
    Slot& s = slot_for(owner, intern_key(key));
    const std::int64_t sum = std::int64_t{static_cast<std::int32_t>(s.bits[0])} + delta;
    const auto clamped = static_cast<std::int32_t>(std::clamp<std::int64_t>(
        sum, std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()));
    if (delta != 0) {
        s.bits[0] = static_cast<std::uint32_t>(clamped);
        view_.reset();
    }
    return DataStatus::Ok;
}

bool DataStore::remove(DataOwner owner, std::string_view key) {
    const std::uint32_t id = key_id(key);
    const auto it = owners_.find(pack(owner));
    if (id == 0 || it == owners_.end()) {
        return false;
    }
    std::vector<Slot>& slots = it->second;
    const auto slot = std::lower_bound(slots.begin(), slots.end(), id,
                                       [](const Slot& s, std::uint32_t k) { return s.key < k; });
    if (slot == slots.end() || slot->key != id) {
        return false;
    }
    release(*slot);
    slots.erase(slot);
    --total_;
    if (slots.empty()) {
        owners_.erase(it);
    }
    view_.reset();
    return true;
}

void DataStore::erase(DataOwner owner) {
    const auto it = owners_.find(pack(owner));
    if (it == owners_.end()) {
        return;
    }
    for (const Slot& s : it->second) {
        release(s);
    }
    total_ -= it->second.size();
    owners_.erase(it);
    view_.reset();
}

DataStatus DataStore::set_private(std::string_view key) {
    if (key.empty() || key.size() > kMaxDataKeyLength) {
        return DataStatus::BadKey;
    }
    if (key_id(key) == 0 && key_names_.size() >= kMaxDataKeyNames) {
        return DataStatus::TooManyNames;
    }
    const std::uint32_t id = intern_key(key);
    if (!private_[id - 1]) {
        private_[id - 1] = true;
        ++private_count_;
        view_.reset();
    }
    return DataStatus::Ok;
}

bool DataStore::is_private(std::string_view key) const {
    const std::uint32_t id = key_id(key);
    return id != 0 && private_[id - 1];
}

int DataStore::type_of(DataOwner owner, std::string_view key) const {
    const Slot* s = find(owner, key);
    return s ? static_cast<int>(s->type) : -1;
}

bool DataStore::get_int(DataOwner owner, std::string_view key, std::int32_t& out) const {
    const Slot* s = find(owner, key, DataType::Int);
    if (s) {
        out = static_cast<std::int32_t>(s->bits[0]);
    }
    return s != nullptr;
}

bool DataStore::get_float(DataOwner owner, std::string_view key, float& out) const {
    const Slot* s = find(owner, key, DataType::Float);
    if (s) {
        out = to_float(s->bits[0]);
    }
    return s != nullptr;
}

bool DataStore::get_bool(DataOwner owner, std::string_view key, bool& out) const {
    const Slot* s = find(owner, key, DataType::Bool);
    if (s) {
        out = s->bits[0] != 0;
    }
    return s != nullptr;
}

bool DataStore::get_vector(DataOwner owner, std::string_view key, Vec3& out) const {
    const Slot* s = find(owner, key, DataType::Vector);
    if (s) {
        out = {to_float(s->bits[0]), to_float(s->bits[1]), to_float(s->bits[2])};
    }
    return s != nullptr;
}

bool DataStore::get_object(DataOwner owner, std::string_view key, ObjectId& out) const {
    const Slot* s = find(owner, key, DataType::Object);
    if (s) {
        out = ObjectId{s->bits[0]};
    }
    return s != nullptr;
}

const std::string* DataStore::get_string(DataOwner owner, std::string_view key) const {
    const Slot* s = find(owner, key, DataType::String);
    return s ? &strings_.get(s->bits[0]) : nullptr;
}

bool DataStore::get(DataOwner owner, std::string_view key, DataValue& out) const {
    const Slot* s = find(owner, key);
    if (s) {
        out = value_of(*s);
    }
    return s != nullptr;
}

std::size_t DataStore::size(DataOwner owner) const {
    const auto it = owners_.find(pack(owner));
    return it == owners_.end() ? 0 : it->second.size();
}

std::vector<std::string_view> DataStore::keys(DataOwner owner, std::string_view prefix) const {
    std::vector<std::string_view> out;
    if (const auto it = owners_.find(pack(owner)); it != owners_.end()) {
        for (const Slot& s : it->second) {
            const std::string_view name = *key_names_[s.key - 1];
            if (name.substr(0, prefix.size()) == prefix) {
                out.push_back(name);
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

DataValue DataStore::value_of(const Slot& s) const {
    switch (s.type) {
    case DataType::Int:
        return data_int(static_cast<std::int32_t>(s.bits[0]));
    case DataType::Float:
        return data_float(to_float(s.bits[0]));
    case DataType::Bool:
        return data_bool(s.bits[0] != 0);
    case DataType::String:
        return data_string(strings_.get(s.bits[0]));
    case DataType::Vector:
        return data_vector({to_float(s.bits[0]), to_float(s.bits[1]), to_float(s.bits[2])});
    case DataType::Object:
        return data_object(ObjectId{s.bits[0]});
    }
    return {};
}

const std::shared_ptr<const DataView>& DataStore::view() const {
    if (view_) {
        return view_;
    }
    auto made = std::make_shared<DataView>();
    made->keys.reserve(key_names_.size());
    for (std::size_t i = 0; i < key_names_.size(); ++i) {
        made->keys.push_back(private_[i] ? std::string{} : *key_names_[i]);
    }
    std::vector<std::uint64_t> owners;
    owners.reserve(owners_.size());
    for (const auto& [owner, slots] : owners_) {
        owners.push_back(owner);
    }
    std::sort(owners.begin(), owners.end());
    made->entries.reserve(total_);
    for (const std::uint64_t packed : owners) {
        const DataOwner owner{static_cast<DataScope>(packed >> 32), static_cast<std::uint32_t>(packed)};
        for (const Slot& s : owners_.at(packed)) {
            // Values kept between games stay on the server.
            if (owner.scope != DataScope::Profile && !private_[s.key - 1]) {
                made->entries.push_back({owner, s.key, value_of(s)});
            }
        }
    }
    view_ = std::move(made);
    return view_;
}

// --- Commands -------------------------------------------------------------------------

bool Simulation::apply_data(const CommandMessage& msg) {
    const auto reject = [&](std::string why) {
        rejection_ = why;
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 std::move(why)});
    };
    // The game only, and an object's data only while the object exists.
    const auto may_write = [&](const DataOwner* owner) {
        if (msg.issuer != kSystemPlayer) {
            reject("only the game may do this");
            return false;
        }
        if (owner && owner->scope == DataScope::Object && !world_.exists(ObjectId{owner->id})) {
            reject("no such object");
            return false;
        }
        if (owner && owner->scope == DataScope::Area && (owner->id == 0 || owner->id > num_virtual_objects())) {
            reject("no such virtual object");
            return false;
        }
        return true;
    };
    const auto report = [&](DataStatus status, const std::string& key) {
        if (status != DataStatus::Ok) {
            reject("data '" + key + "': " + data_status_text(status));
        }
    };
    DataStore& data = world_.data();
    if (const auto* set = msg.command.get_if<cmd::SetData>()) {
        if (may_write(&set->owner)) {
            report(data.set(set->owner, set->key, set->value), set->key);
        }
    } else if (const auto* remove = msg.command.get_if<cmd::RemoveData>()) {
        if (may_write(&remove->owner)) {
            data.remove(remove->owner, remove->key);
        }
    } else if (const auto* add = msg.command.get_if<cmd::AddData>()) {
        if (may_write(&add->owner)) {
            report(data.add(add->owner, add->key, add->delta), add->key);
        }
    } else if (const auto* hide = msg.command.get_if<cmd::SetDataPrivate>()) {
        if (may_write(nullptr)) {
            report(data.set_private(hide->key), hide->key);
        }
    } else {
        return false;
    }
    return true;
}

} // namespace oe::sim
