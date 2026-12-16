#include "oe/editor/map_commands.hpp"

#include <cmath>

namespace oe::editor {
namespace {

// --- Bytes -------------------------------------------------------------------------------------

constexpr int kMaxDepth = 32;               // of a property tree
constexpr std::uint32_t kMaxList = 1 << 20; // of any list in a record

void write_vec(ByteWriter& out, Vec3 v) {
    out.f32(v.x);
    out.f32(v.y);
    out.f32(v.z);
}

bool read_vec(ByteReader& in, Vec3& v) {
    const auto x = in.f32(), y = in.f32(), z = in.f32();
    if (!x || !y || !z) {
        return false;
    }
    v = {*x, *y, *z};
    return true;
}

void write_box(ByteWriter& out, const Aabb& b) {
    write_vec(out, b.min);
    write_vec(out, b.max);
}

bool read_box(ByteReader& in, Aabb& b) {
    return read_vec(in, b.min) && read_vec(in, b.max);
}

void write_mat(ByteWriter& out, const Mat3& m) {
    for (const auto& row : m.m) {
        for (const float v : row) {
            out.f32(v);
        }
    }
}

bool read_mat(ByteReader& in, Mat3& m) {
    for (auto& row : m.m) {
        for (float& v : row) {
            const auto read = in.f32();
            if (!read) {
                return false;
            }
            v = *read;
        }
    }
    return true;
}

// A count that the bytes left could hold, `smallest` each.
std::optional<std::uint32_t> read_count(ByteReader& in, std::size_t smallest) {
    const auto n = in.u32();
    if (!n || *n > kMaxList || std::size_t{*n} * smallest > in.remaining()) {
        return std::nullopt;
    }
    return n;
}

void write_node(ByteWriter& out, const model::PropertyNode& node) {
    out.text(node.name);
    out.u32(static_cast<std::uint32_t>(node.properties.size()));
    for (const model::Property& p : node.properties) {
        out.text(p.key);
        out.u8(static_cast<std::uint8_t>(p.value.index()));
        if (const auto* i = std::get_if<std::int32_t>(&p.value)) {
            out.u32(static_cast<std::uint32_t>(*i));
        } else if (const auto* f = std::get_if<float>(&p.value)) {
            out.f32(*f);
        } else {
            out.text(std::get<std::string>(p.value));
        }
    }
    out.u32(static_cast<std::uint32_t>(node.child_groups.size()));
    for (const std::uint32_t g : node.child_groups) {
        out.u32(g);
    }
    out.u32(static_cast<std::uint32_t>(node.children.size()));
    for (const model::PropertyNode& child : node.children) {
        write_node(out, child);
    }
}

bool read_node(ByteReader& in, model::PropertyNode& node, int depth) {
    auto name = read_text(in);
    const auto properties = name ? read_count(in, 9) : std::nullopt;
    if (!properties || depth > kMaxDepth) {
        return false;
    }
    node.name = std::move(*name);
    for (std::uint32_t i = 0; i < *properties; ++i) {
        auto key = read_text(in);
        const auto type = in.u8();
        if (!key || !type) {
            return false;
        }
        model::Property p{std::move(*key), std::int32_t{0}};
        if (*type == 0) {
            const auto v = in.i32();
            if (!v) {
                return false;
            }
            p.value = *v;
        } else if (*type == 1) {
            const auto v = in.f32();
            if (!v) {
                return false;
            }
            p.value = *v;
        } else if (*type == 2) {
            auto v = read_text(in);
            if (!v) {
                return false;
            }
            p.value = std::move(*v);
        } else {
            return false;
        }
        node.properties.push_back(std::move(p));
    }
    const auto groups = read_count(in, 4);
    if (!groups) {
        return false;
    }
    for (std::uint32_t i = 0; i < *groups; ++i) {
        const auto g = in.u32();
        if (!g) {
            return false;
        }
        node.child_groups.push_back(*g);
    }
    const auto children = read_count(in, 16);
    if (!children) {
        return false;
    }
    for (std::uint32_t i = 0; i < *children; ++i) {
        if (!read_node(in, node.children.emplace_back(), depth + 1)) {
            return false;
        }
    }
    return true;
}

void write_record(ByteWriter& out, const model::MapObject& o) {
    out.u8(static_cast<std::uint8_t>(o.kind));
    out.u32(o.id);
    out.text(o.name);
    out.text(o.category);
    out.text(o.prototype);
    write_box(out, o.bounds);
    write_vec(out, o.position);
    write_mat(out, o.rotation);
    out.u32(static_cast<std::uint32_t>(o.children.size()));
    for (const std::uint32_t c : o.children) {
        out.u32(c);
    }
    out.text(o.animation);
    out.u32(static_cast<std::uint32_t>(o.commands.size()));
    for (const std::string& c : o.commands) {
        out.text(c);
    }
    out.text(o.path);
    write_node(out, o.extra);
}

bool read_record(ByteReader& in, model::MapObject& o) {
    const auto kind = in.u8();
    const auto id = in.u32();
    auto name = read_text(in);
    auto category = read_text(in);
    auto prototype = read_text(in);
    if (!kind || *kind > static_cast<std::uint8_t>(model::MapObjectKind::OpenHouse) || !id || !name ||
        !category || !prototype || !read_box(in, o.bounds) || !read_vec(in, o.position) ||
        !read_mat(in, o.rotation)) {
        return false;
    }
    o.kind = static_cast<model::MapObjectKind>(*kind);
    o.id = *id;
    o.name = std::move(*name);
    o.category = std::move(*category);
    o.prototype = std::move(*prototype);
    const auto children = read_count(in, 4);
    if (!children) {
        return false;
    }
    for (std::uint32_t i = 0; i < *children; ++i) {
        const auto c = in.u32();
        if (!c) {
            return false;
        }
        o.children.push_back(*c);
    }
    auto animation = read_text(in);
    const auto commands = animation ? read_count(in, 4) : std::nullopt;
    if (!commands) {
        return false;
    }
    o.animation = std::move(*animation);
    for (std::uint32_t i = 0; i < *commands; ++i) {
        auto c = read_text(in);
        if (!c) {
            return false;
        }
        o.commands.push_back(std::move(*c));
    }
    auto path = read_text(in);
    if (!path) {
        return false;
    }
    o.path = std::move(*path);
    return read_node(in, o.extra, 0);
}

std::size_t node_bytes(const model::PropertyNode& node) {
    std::size_t n = sizeof(node) + node.name.capacity() + node.child_groups.capacity() * 4;
    for (const model::Property& p : node.properties) {
        n += sizeof(p) + p.key.capacity();
        if (const auto* s = std::get_if<std::string>(&p.value)) {
            n += s->capacity();
        }
    }
    for (const model::PropertyNode& child : node.children) {
        n += node_bytes(child);
    }
    return n;
}

std::size_t record_bytes(const model::MapObject& o) {
    std::size_t n = sizeof(o) + o.name.capacity() + o.category.capacity() + o.prototype.capacity() +
                    o.animation.capacity() + o.path.capacity() + o.children.capacity() * 4 +
                    node_bytes(o.extra) - sizeof(o.extra);
    for (const std::string& c : o.commands) {
        n += sizeof(c) + c.capacity();
    }
    return n;
}

void write_placement(ByteWriter& out, const Placement& p) {
    write_vec(out, p.position);
    write_mat(out, p.rotation);
    write_vec(out, p.scale);
    write_box(out, p.bounds);
}

bool read_placement(ByteReader& in, Placement& p) {
    return read_vec(in, p.position) && read_mat(in, p.rotation) && read_vec(in, p.scale) &&
           read_box(in, p.bounds);
}

// --- Commands ----------------------------------------------------------------------------------

// The whole list of placed objects is one part: a map has no files yet, and a name for every object
// would cost more than the edit.
constexpr const char* kObjects = "objects";

class MapCommand : public CommandOf<MapDocument> {
  public:
    explicit MapCommand(std::string label) : label_(std::move(label)) {}
    std::string label() const override { return label_; }
    void parts(std::vector<std::string>& out) const override { out.emplace_back(kObjects); }

  protected:
    std::string label_;
};

class AddObjects final : public MapCommand {
  public:
    AddObjects(std::vector<ObjectState> objects, std::string label)
        : MapCommand(std::move(label)), objects_(std::move(objects)) {}

    std::string_view type() const override { return "map.add"; }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this);
        for (const ObjectState& s : objects_) {
            n += sizeof(s) + record_bytes(s.object) - sizeof(s.object);
        }
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(objects_.size()));
        for (const ObjectState& s : objects_) {
            write_object_state(out, s);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        std::vector<ElementId> ids;
        ids.reserve(objects_.size());
        for (const ObjectState& s : objects_) {
            d.put(s);
            ids.push_back(s.id);
        }
        d.selection().assign(std::move(ids));
    }
    void revert_in(MapDocument& d) override {
        std::vector<ElementId> ids;
        ids.reserve(objects_.size());
        for (const ObjectState& s : objects_) {
            d.set_removed(s.id, true);
            ids.push_back(s.id);
        }
        d.selection().remove_all(ids);
    }
    std::vector<ObjectState> objects_;
};

class RemoveObjects final : public MapCommand {
  public:
    RemoveObjects(std::vector<ElementId> ids, std::string label)
        : MapCommand(std::move(label)), ids_(std::move(ids)) {}

    std::string_view type() const override { return "map.remove"; }
    std::size_t bytes() const override { return sizeof(*this) + ids_.capacity() * sizeof(ElementId); }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(ids_.size()));
        for (const ElementId id : ids_) {
            out.u64(id.value);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const ElementId id : ids_) {
            d.set_removed(id, true);
        }
        d.selection().remove_all(ids_);
    }
    void revert_in(MapDocument& d) override {
        for (const ElementId id : ids_) {
            d.set_removed(id, false);
        }
    }
    std::vector<ElementId> ids_;
};

// Old and new values of some objects, mergeable within one gesture.
template <class Change> class ChangeCommand : public MapCommand {
  public:
    ChangeCommand(std::vector<Change> changes, std::string label, std::uint64_t gesture)
        : MapCommand(std::move(label)), changes_(std::move(changes)), gesture_(gesture) {}

    bool merge(const Command& next) override {
        const auto* other = dynamic_cast<const ChangeCommand*>(&next);
        if (!other || gesture_ == 0 || other->gesture_ != gesture_ ||
            other->changes_.size() != changes_.size()) {
            return false;
        }
        for (std::size_t i = 0; i < changes_.size(); ++i) {
            if (changes_[i].id != other->changes_[i].id) {
                return false;
            }
        }
        for (std::size_t i = 0; i < changes_.size(); ++i) {
            changes_[i].after = other->changes_[i].after;
        }
        return true;
    }

  protected:
    std::vector<Change> changes_;
    std::uint64_t gesture_;
};

class SetPlacements final : public ChangeCommand<PlacementChange> {
  public:
    using ChangeCommand::ChangeCommand;
    std::string_view type() const override { return "map.place"; }
    std::size_t bytes() const override {
        return sizeof(*this) + changes_.capacity() * sizeof(PlacementChange);
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u64(gesture_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const PlacementChange& c : changes_) {
            out.u64(c.id.value);
            write_placement(out, c.before);
            write_placement(out, c.after);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const PlacementChange& c : changes_) {
            d.set_placement(c.id, c.after);
        }
    }
    void revert_in(MapDocument& d) override {
        for (const PlacementChange& c : changes_) {
            d.set_placement(c.id, c.before);
        }
    }
};

class SetFlags final : public MapCommand {
  public:
    SetFlags(std::vector<FlagChange> changes, std::string label)
        : MapCommand(std::move(label)), changes_(std::move(changes)) {}
    std::string_view type() const override { return "map.flags"; }
    std::size_t bytes() const override { return sizeof(*this) + changes_.capacity() * sizeof(FlagChange); }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const FlagChange& c : changes_) {
            out.u64(c.id.value);
            out.u8(static_cast<std::uint8_t>((c.hidden_before ? 1 : 0) | (c.locked_before ? 2 : 0) |
                                             (c.hidden ? 4 : 0) | (c.locked ? 8 : 0)));
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const FlagChange& c : changes_) {
            d.set_flags(c.id, c.hidden, c.locked);
        }
    }
    void revert_in(MapDocument& d) override {
        for (const FlagChange& c : changes_) {
            d.set_flags(c.id, c.hidden_before, c.locked_before);
        }
    }
    std::vector<FlagChange> changes_;
};

class SetGroups final : public MapCommand {
  public:
    SetGroups(std::vector<GroupChange> changes, std::string label)
        : MapCommand(std::move(label)), changes_(std::move(changes)) {}
    std::string_view type() const override { return "map.group"; }
    std::size_t bytes() const override { return sizeof(*this) + changes_.capacity() * sizeof(GroupChange); }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const GroupChange& c : changes_) {
            out.u64(c.id.value);
            out.u64(c.before);
            out.u64(c.after);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const GroupChange& c : changes_) {
            d.set_group(c.id, c.after);
        }
    }
    void revert_in(MapDocument& d) override {
        for (const GroupChange& c : changes_) {
            d.set_group(c.id, c.before);
        }
    }
    std::vector<GroupChange> changes_;
};

class SetObjects final : public ChangeCommand<ObjectChange> {
  public:
    using ChangeCommand::ChangeCommand;
    std::string_view type() const override { return "map.set"; }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this) + changes_.capacity() * sizeof(ObjectChange);
        for (const ObjectChange& c : changes_) {
            n += record_bytes(c.before) + record_bytes(c.after) - 2 * sizeof(model::MapObject);
        }
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u64(gesture_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const ObjectChange& c : changes_) {
            out.u64(c.id.value);
            write_record(out, c.before);
            write_record(out, c.after);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const ObjectChange& c : changes_) {
            d.set_object(c.id, c.after);
        }
    }
    void revert_in(MapDocument& d) override {
        for (const ObjectChange& c : changes_) {
            d.set_object(c.id, c.before);
        }
    }
};

// --- Loaders -----------------------------------------------------------------------------------

std::unique_ptr<Command> load_add(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? read_count(in, 32) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<ObjectState> objects;
    for (std::uint32_t i = 0; i < *n; ++i) {
        auto s = read_object_state(in);
        if (!s) {
            return nullptr;
        }
        objects.push_back(std::move(*s));
    }
    return add_objects(std::move(objects), std::move(*label));
}

std::unique_ptr<Command> load_remove(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? read_count(in, 8) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<ElementId> ids;
    for (std::uint32_t i = 0; i < *n; ++i) {
        const auto id = in.u64();
        if (!id) {
            return nullptr;
        }
        ids.push_back({*id});
    }
    return remove_objects(std::move(ids), std::move(*label));
}

std::unique_ptr<Command> load_placements(ByteReader& in) {
    auto label = read_text(in);
    const auto gesture = in.u64();
    const auto n = label && gesture ? read_count(in, 8 + 2 * 84) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<PlacementChange> changes(*n);
    for (PlacementChange& c : changes) {
        const auto id = in.u64();
        if (!id || !read_placement(in, c.before) || !read_placement(in, c.after)) {
            return nullptr;
        }
        c.id = {*id};
    }
    return set_placements(std::move(changes), std::move(*label), *gesture);
}

std::unique_ptr<Command> load_flags(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? read_count(in, 9) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<FlagChange> changes(*n);
    for (FlagChange& c : changes) {
        const auto id = in.u64();
        const auto bits = in.u8();
        if (!id || !bits) {
            return nullptr;
        }
        c = {{*id}, (*bits & 1) != 0, (*bits & 2) != 0, (*bits & 4) != 0, (*bits & 8) != 0};
    }
    return set_flags(std::move(changes), std::move(*label));
}

std::unique_ptr<Command> load_groups(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? read_count(in, 24) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<GroupChange> changes(*n);
    for (GroupChange& c : changes) {
        const auto id = in.u64(), before = in.u64(), after = in.u64();
        if (!id || !before || !after) {
            return nullptr;
        }
        c = {{*id}, *before, *after};
    }
    return set_groups(std::move(changes), std::move(*label));
}

std::unique_ptr<Command> load_objects(ByteReader& in) {
    auto label = read_text(in);
    const auto gesture = in.u64();
    const auto n = label && gesture ? read_count(in, 32) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<ObjectChange> changes(*n);
    for (ObjectChange& c : changes) {
        const auto id = in.u64();
        if (!id || !read_record(in, c.before) || !read_record(in, c.after)) {
            return nullptr;
        }
        c.id = {*id};
    }
    return set_objects(std::move(changes), std::move(*label), *gesture);
}

} // namespace

void write_object_state(ByteWriter& out, const ObjectState& state) {
    out.u64(state.id.value);
    write_record(out, state.object);
    write_vec(out, state.scale);
    out.u64(state.group);
    out.u8(static_cast<std::uint8_t>((state.hidden ? 1 : 0) | (state.locked ? 2 : 0)));
}

std::optional<ObjectState> read_object_state(ByteReader& in) {
    ObjectState s;
    const auto id = in.u64();
    if (!id || !*id || !read_record(in, s.object) || !read_vec(in, s.scale)) {
        return std::nullopt;
    }
    const auto group = in.u64();
    const auto bits = in.u8();
    if (!group || !bits) {
        return std::nullopt;
    }
    s.id = {*id};
    s.group = *group;
    s.hidden = (*bits & 1) != 0;
    s.locked = (*bits & 2) != 0;
    return s;
}

std::unique_ptr<Command> add_objects(std::vector<ObjectState> objects, std::string label) {
    return std::make_unique<AddObjects>(std::move(objects), std::move(label));
}

std::unique_ptr<Command> remove_objects(std::vector<ElementId> ids, std::string label) {
    return std::make_unique<RemoveObjects>(std::move(ids), std::move(label));
}

std::unique_ptr<Command> set_placements(std::vector<PlacementChange> changes, std::string label,
                                        std::uint64_t gesture) {
    return std::make_unique<SetPlacements>(std::move(changes), std::move(label), gesture);
}

std::unique_ptr<Command> set_flags(std::vector<FlagChange> changes, std::string label) {
    return std::make_unique<SetFlags>(std::move(changes), std::move(label));
}

std::unique_ptr<Command> set_groups(std::vector<GroupChange> changes, std::string label) {
    return std::make_unique<SetGroups>(std::move(changes), std::move(label));
}

std::unique_ptr<Command> set_objects(std::vector<ObjectChange> changes, std::string label,
                                     std::uint64_t gesture) {
    return std::make_unique<SetObjects>(std::move(changes), std::move(label), gesture);
}

const CommandRegistry& map_commands() {
    static const CommandRegistry registry = [] {
        CommandRegistry r;
        r.add("map.add", load_add);
        r.add("map.remove", load_remove);
        r.add("map.place", load_placements);
        r.add("map.flags", load_flags);
        r.add("map.group", load_groups);
        r.add("map.set", load_objects);
        return r;
    }();
    return registry;
}

const CommandRegistry& MapDocument::commands() const {
    return map_commands();
}

} // namespace oe::editor
