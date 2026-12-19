#include "oe/editor/prototype_document.hpp"

#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/prototype.hpp"

#include <algorithm>
#include <utility>

namespace oe::editor {
namespace {

constexpr std::uint32_t kMaxList = 4096; // of any list in a record

// --- Bytes -------------------------------------------------------------------------------------

void write(ByteWriter& out, bool v) {
    out.u8(v ? 1 : 0);
}
void write(ByteWriter& out, int v) {
    out.u32(static_cast<std::uint32_t>(v));
}
void write(ByteWriter& out, std::uint32_t v) {
    out.u32(v);
}
void write(ByteWriter& out, std::uint64_t v) {
    out.u64(v);
}
void write(ByteWriter& out, float v) {
    out.f32(v);
}
void write(ByteWriter& out, const std::string& v) {
    out.text(v);
}
void write(ByteWriter& out, Vec3 v) {
    out.f32(v.x);
    out.f32(v.y);
    out.f32(v.z);
}
void write(ByteWriter& out, model::Color8 c) {
    out.u8(c.r);
    out.u8(c.g);
    out.u8(c.b);
    out.u8(c.a);
}
void write(ByteWriter& out, model::LightGroup v) {
    out.u8(static_cast<std::uint8_t>(v));
}
void write(ByteWriter& out, model::LightSchedule v) {
    out.u8(static_cast<std::uint8_t>(v));
}
void write(ByteWriter& out, std::uint8_t v) {
    out.u8(v);
}
void write(ByteWriter& out, const model::PropertyValue& v) {
    out.u8(static_cast<std::uint8_t>(v.index()));
    if (const auto* i = std::get_if<std::int32_t>(&v)) {
        out.u32(static_cast<std::uint32_t>(*i));
    } else if (const auto* f = std::get_if<float>(&v)) {
        out.f32(*f);
    } else {
        out.text(std::get<std::string>(v));
    }
}
void write(ByteWriter& out, model::LightShape v) {
    out.u8(static_cast<std::uint8_t>(v));
}
void write(ByteWriter& out, model::LightSource v) {
    out.u8(static_cast<std::uint8_t>(v));
}
void write(ByteWriter& out, model::WigWag v) {
    out.u8(static_cast<std::uint8_t>(v));
}
void write(ByteWriter& out, const model::Flash& f) {
    write(out, f.rate_hz);
    write(out, f.phase);
    write(out, f.threshold);
    write(out, f.full);
}
void write(ByteWriter& out, const model::Corona& c) {
    write(out, c.texture);
    write(out, c.size);
}
void write(ByteWriter& out, const std::array<float, 2>& v) {
    write(out, v[0]);
    write(out, v[1]);
}
void write(ByteWriter& out, model::PolygonBlend v) {
    out.u8(static_cast<std::uint8_t>(v));
}
void write(ByteWriter& out, const std::array<Vec3, 4>& v) {
    for (const Vec3& p : v) {
        write(out, p);
    }
}
void write(ByteWriter& out, const model::PatternRow& r);
void write(ByteWriter& out, const model::LitPolygon& p);
void write(ByteWriter& out, const model::GroundGlow& g);
template <class T> void write(ByteWriter& out, const std::optional<T>& v) {
    write(out, v.has_value());
    if (v) {
        write(out, *v);
    }
}
template <class T> void write(ByteWriter& out, const std::vector<T>& v) {
    out.u32(static_cast<std::uint32_t>(v.size()));
    for (const T& item : v) {
        write(out, item);
    }
}
void write(ByteWriter& out, const model::PatternRow& r) {
    write(out, r.lights);
    write(out, r.wigwag);
    write(out, r.on);
}
void write(ByteWriter& out, const model::LitPolygon& p) {
    write(out, p.points);
    write(out, p.color);
    write(out, p.texture);
    write(out, p.blend);
}
void write(ByteWriter& out, const model::GroundGlow& g) {
    write(out, g.corners);
    write(out, g.texture);
    write(out, g.color);
}

bool read(ByteReader& in, bool& v) {
    const auto b = in.u8();
    if (!b || *b > 1) {
        return false;
    }
    v = *b == 1;
    return true;
}
bool read(ByteReader& in, std::uint32_t& v) {
    const auto x = in.u32();
    if (x) {
        v = *x;
    }
    return x.has_value();
}
bool read(ByteReader& in, int& v) {
    std::uint32_t x = 0;
    if (!read(in, x)) {
        return false;
    }
    v = static_cast<int>(x);
    return true;
}
bool read(ByteReader& in, std::uint64_t& v) {
    const auto x = in.u64();
    if (x) {
        v = *x;
    }
    return x.has_value();
}
bool read(ByteReader& in, float& v) {
    const auto x = in.f32();
    if (x) {
        v = *x;
    }
    return x.has_value();
}
bool read(ByteReader& in, std::string& v) {
    auto x = read_text(in);
    if (x) {
        v = std::move(*x);
    }
    return x.has_value();
}
bool read(ByteReader& in, Vec3& v) {
    return read(in, v.x) && read(in, v.y) && read(in, v.z);
}
bool read(ByteReader& in, model::Color8& c) {
    const auto r = in.u8(), g = in.u8(), b = in.u8(), a = in.u8();
    if (!r || !g || !b || !a) {
        return false;
    }
    c = {*r, *g, *b, *a};
    return true;
}
template <class E> bool read_enum(ByteReader& in, E& v, E last) {
    const auto x = in.u8();
    if (!x || *x > static_cast<std::uint8_t>(last)) {
        return false;
    }
    v = static_cast<E>(*x);
    return true;
}
bool read(ByteReader& in, model::LightGroup& v) {
    return read_enum(in, v, model::LightGroup::BlinkerRight);
}
bool read(ByteReader& in, model::LightSchedule& v) {
    return read_enum(in, v, model::LightSchedule::RandomNight);
}
bool read(ByteReader& in, std::uint8_t& v) {
    const auto x = in.u8();
    if (x) {
        v = *x;
    }
    return x.has_value();
}
bool read(ByteReader& in, model::PropertyValue& v) {
    const auto kind = in.u8();
    if (!kind) {
        return false;
    }
    if (*kind == 0) {
        const auto x = in.u32();
        v = static_cast<std::int32_t>(x.value_or(0));
        return x.has_value();
    }
    if (*kind == 1) {
        const auto x = in.f32();
        v = x.value_or(0.0f);
        return x.has_value();
    }
    if (*kind == 2) {
        auto x = read_text(in);
        v = x ? std::move(*x) : std::string();
        return x.has_value();
    }
    return false;
}
bool read(ByteReader& in, model::LightShape& v) {
    return read_enum(in, v, model::LightShape::Linear);
}
bool read(ByteReader& in, model::LightSource& v) {
    return read_enum(in, v, model::LightSource::Halogen);
}
bool read(ByteReader& in, model::WigWag& v) {
    return read_enum(in, v, model::WigWag::TailRight);
}
bool read(ByteReader& in, model::Flash& f) {
    return read(in, f.rate_hz) && read(in, f.phase) && read(in, f.threshold) && read(in, f.full);
}
bool read(ByteReader& in, model::Corona& c) {
    return read(in, c.texture) && read(in, c.size);
}
bool read(ByteReader& in, std::array<float, 2>& v) {
    return read(in, v[0]) && read(in, v[1]);
}
bool read(ByteReader& in, model::PolygonBlend& v) {
    return read_enum(in, v, model::PolygonBlend::Darken);
}
bool read(ByteReader& in, std::array<Vec3, 4>& v) {
    return read(in, v[0]) && read(in, v[1]) && read(in, v[2]) && read(in, v[3]);
}
bool read(ByteReader& in, model::PatternRow& r);
bool read(ByteReader& in, model::LitPolygon& p);
bool read(ByteReader& in, model::GroundGlow& g);
template <class T> bool read(ByteReader& in, std::optional<T>& v) {
    bool has = false;
    if (!read(in, has)) {
        return false;
    }
    v.reset();
    return !has || read(in, v.emplace());
}
template <class T> bool read(ByteReader& in, std::vector<T>& v) {
    const auto n = in.u32();
    if (!n || *n > kMaxList || *n > in.remaining()) {
        return false;
    }
    v.clear();
    v.resize(*n);
    for (T& item : v) {
        if (!read(in, item)) {
            return false;
        }
    }
    return true;
}
bool read(ByteReader& in, model::PatternRow& r) {
    return read(in, r.lights) && read(in, r.wigwag) && read(in, r.on);
}
bool read(ByteReader& in, model::LitPolygon& p) {
    return read(in, p.points) && read(in, p.color) && read(in, p.texture) && read(in, p.blend);
}
bool read(ByteReader& in, model::GroundGlow& g) {
    return read(in, g.corners) && read(in, g.texture) && read(in, g.color);
}

// The fields of each kind of entry, for writing and reading alike.
void write(ByteWriter& out, const TreeItem& item) {
    model::PrototypeDefinition snapshot;
    snapshot.tree = item.tree;
    write(out, codec::native::write_prototype(snapshot));
}

bool read(ByteReader& in, TreeItem& item) {
    std::string text;
    if (!read(in, text)) {
        return false;
    }
    std::vector<std::string> warnings;
    auto parsed = codec::native::read_prototype(text, &warnings);
    if (!parsed || !warnings.empty()) {
        return false;
    }
    item.tree = std::move(parsed->tree);
    return true;
}

template <class T, class Fn> bool fields(T&& v, Fn&& f) {
    using Item = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<Item, model::SetupLight>) {
        return f(v.id) && f(v.legacy) && f(v.position) && f(v.color) && f(v.range) && f(v.intensity) &&
               f(v.shape) && f(v.direction) && f(v.cone) && f(v.source) && f(v.rise) && f(v.fall) &&
               f(v.flash) && f(v.corona) && f(v.polygons) && f(v.glow);
    } else if constexpr (std::is_same_v<Item, model::Beacon>) {
        return f(v.id) && f(v.position) && f(v.color) && f(v.rpm) && f(v.beams) && f(v.cone) && f(v.range) &&
               f(v.intensity) && f(v.shape) && f(v.groups) && f(v.corona) && f(v.sweep) && f(v.angle) &&
               f(v.start) && f(v.replaces);
    } else if constexpr (std::is_same_v<Item, model::StepPattern>) {
        return f(v.id) && f(v.bpm) && f(v.steps) && f(v.rows);
    } else if constexpr (std::is_same_v<Item, model::LightGroupDef>) {
        return f(v.name) && f(v.priority) && f(v.lights) && f(v.patterns);
    } else if constexpr (std::is_same_v<Item, model::GlowSurface>) {
        return f(v.light) && f(v.mesh) && f(v.material) && f(v.model) && f(v.position) && f(v.intensity);
    } else if constexpr (std::is_same_v<Item, model::LightMove>) {
        return f(v.legacy) && f(v.index) && f(v.position);
    } else if constexpr (std::is_same_v<Item, model::Light>) {
        return f(v.id) && f(v.group) && f(v.schedule) && f(v.states) && f(v.position) && f(v.flash) &&
               f(v.corona) && f(v.polygons) && f(v.glow);
    } else if constexpr (std::is_same_v<Item, TreeItem>) {
        return f(v);
    } else if constexpr (std::is_same_v<Item, PropertyItem>) {
        return f(v.path) && f(v.key) && f(v.value);
    } else {
        static_assert(std::is_same_v<Item, LightSettings>);
        return f(v.sync) && f(v.blue_switch) && f(v.hidden);
    }
}

void write_item(ByteWriter& out, const LightItem& item) {
    out.u8(static_cast<std::uint8_t>(item.index()));
    std::visit(
        [&](const auto& v) {
            fields(v, [&](const auto& field) {
                write(out, field);
                return true;
            });
        },
        item);
}

template <std::size_t I = 0> bool read_item(ByteReader& in, std::size_t kind, LightItem& out) {
    if constexpr (I < std::variant_size_v<LightItem>) {
        if (kind != I) {
            return read_item<I + 1>(in, kind, out);
        }
        auto& v = out.emplace<I>();
        return fields(v, [&](auto& field) { return read(in, field); });
    } else {
        return false;
    }
}

bool read_optional_item(ByteReader& in, std::optional<LightItem>& out) {
    bool has = false;
    if (!read(in, has)) {
        return false;
    }
    if (!has) {
        return true;
    }
    const auto kind = in.u8();
    return kind && read_item(in, *kind, out.emplace());
}

void write_optional_item(ByteWriter& out, const std::optional<LightItem>& item) {
    write(out, item.has_value());
    if (item) {
        write_item(out, *item);
    }
}

// --- The command -------------------------------------------------------------------------------

class LightCommand final : public CommandOf<PrototypeDocument> {
  public:
    LightCommand(std::vector<LightChange> changes, std::string label, std::uint64_t gesture)
        : changes_(std::move(changes)), label_(std::move(label)), gesture_(gesture) {}

    std::string_view type() const override { return "lights.edit"; }
    std::string label() const override { return label_; }
    void parts(std::vector<std::string>& out) const override { out.emplace_back("lights"); }

    bool merge(const Command& next) override {
        const auto* other = dynamic_cast<const LightCommand*>(&next);
        if (!other || gesture_ == 0 || other->gesture_ != gesture_ ||
            other->changes_.size() != changes_.size()) {
            return false;
        }
        for (std::size_t i = 0; i < changes_.size(); ++i) {
            const LightChange &a = changes_[i], &b = other->changes_[i];
            // `a` may have added the entry that the rest of the drag then moves.
            if (a.index != b.index || !a.after || !b.before || !b.after ||
                a.after->index() != b.after->index()) {
                return false;
            }
        }
        for (std::size_t i = 0; i < changes_.size(); ++i) {
            changes_[i].after = other->changes_[i].after;
        }
        return true;
    }

    std::size_t bytes() const override {
        ByteWriter out;
        write(out);
        return sizeof(*this) + out.data().size();
    }

    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u64(gesture_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const LightChange& c : changes_) {
            out.u32(c.index);
            write_optional_item(out, c.before);
            write_optional_item(out, c.after);
        }
    }

    static std::unique_ptr<Command> read(ByteReader& in) {
        auto label = read_text(in);
        const auto gesture = in.u64();
        const auto count = in.u32();
        if (!label || !gesture || !count || *count > kMaxList || *count > in.remaining()) {
            return nullptr;
        }
        std::vector<LightChange> changes(*count);
        for (LightChange& c : changes) {
            const auto index = in.u32();
            if (!index || !read_optional_item(in, c.before) || !read_optional_item(in, c.after)) {
                return nullptr;
            }
            c.index = *index;
        }
        return std::make_unique<LightCommand>(std::move(changes), std::move(*label), *gesture);
    }

  protected:
    void apply_to(PrototypeDocument& document) override {
        for (const LightChange& c : changes_) {
            document.apply(c, true);
        }
    }
    void revert_in(PrototypeDocument& document) override {
        for (auto c = changes_.rbegin(); c != changes_.rend(); ++c) {
            document.apply(*c, false);
        }
    }

  private:
    std::vector<LightChange> changes_;
    std::string label_;
    std::uint64_t gesture_;
};

template <class T>
void change_list(std::vector<T>& list, const std::optional<LightItem>& from,
                 const std::optional<LightItem>& to, std::uint32_t index) {
    const T* next = to ? std::get_if<T>(&*to) : nullptr;
    if (to && !next) {
        return;
    }
    if (!from) {
        if (next && index <= list.size()) {
            list.insert(list.begin() + index, *next);
        }
    } else if (index < list.size()) {
        if (next) {
            list[index] = *next;
        } else {
            list.erase(list.begin() + index);
        }
    }
}

model::PropertyNode* node_at(model::PropertyDocument& tree, const std::vector<std::uint32_t>& path) {
    model::PropertyNode* n = &tree.root;
    for (const std::uint32_t i : path) {
        if (i >= n->children.size()) {
            return nullptr;
        }
        n = &n->children[i];
    }
    return n;
}

// A property added (no `from`), removed (no `to`) or given another value.
void change_property(PrototypeDocument&, model::PropertyDocument& tree, const std::optional<LightItem>& from,
                     const std::optional<LightItem>& to, std::uint32_t index) {
    const PropertyItem* before = from ? std::get_if<PropertyItem>(&*from) : nullptr;
    const PropertyItem* after = to ? std::get_if<PropertyItem>(&*to) : nullptr;
    const PropertyItem* any = after ? after : before;
    if (!any || (from && !before) || (to && !after)) {
        return;
    }
    model::PropertyNode* node = node_at(tree, any->path);
    if (!node) {
        return;
    }
    if (!before) {
        node->properties.insert(node->properties.begin() + std::min<std::size_t>(index, node->properties.size()),
                                model::Property{after->key, after->value});
    } else if (index < node->properties.size() && node->properties[index].key == before->key) {
        if (after) {
            node->properties[index].value = after->value;
        } else {
            node->properties.erase(node->properties.begin() + index);
        }
    }
}

} // namespace

std::string light_sidecar_path(std::string_view prototype) {
    return codec::native::light_setup_path(prototype);
}

std::string prototype_file_path(std::string_view prototype) {
    return codec::native::native_prototype_path(prototype);
}

bool same_light_item(const LightItem& a, const LightItem& b) {
    ByteWriter x, y;
    write_item(x, a);
    write_item(y, b);
    return x.data() == y.data();
}

std::unique_ptr<Command> light_command(std::vector<LightChange> changes, std::string label,
                                       std::uint64_t gesture) {
    return std::make_unique<LightCommand>(std::move(changes), std::move(label), gesture);
}

Bytes PrototypeDocument::write() const {
    namespace native = codec::native;
    const native::Table whole = native::prototype_table(definition_);
    const std::string text = base_ ? native::write_prototype_table(native::diff_prototype(*base_, whole))
                                   : native::write_prototype_table(whole);
    return Bytes(text.begin(), text.end());
}

void PrototypeDocument::assign(model::PrototypeDefinition definition, std::optional<codec::native::Table> base) {
    definition_ = std::move(definition);
    base_ = std::move(base);
    selection().clear();
    ++revision_;
}

Result<void> PrototypeDocument::read(ByteView data) {
    namespace native = codec::native;
    auto own = native::parse_prototype(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
    if (!own) {
        return own.error();
    }
    std::optional<native::Table> base;
    std::vector<std::string> warnings;
    native::Table complete;
    if (const std::string extends = native::prototype_extends(*own); !extends.empty()) {
        if (!loader_) {
            return make_error("the prototype extends " + extends + " and there is no way to read it here");
        }
        auto loaded = loader_(extends);
        if (!loaded) {
            return make_error("base " + extends + ": " + loaded.error().message);
        }
        auto resolved = native::resolve_prototype(*loaded, *own);
        if (!resolved) {
            return resolved.error();
        }
        complete = std::move(*resolved);
        base = std::move(*loaded);
    } else {
        complete = std::move(*own);
    }
    auto definition = native::prototype_from_table(complete, &warnings);
    if (!definition) {
        return definition.error();
    }
    definition_ = std::move(*definition);
    base_ = std::move(base);
    warnings_ = std::move(warnings);
    selection().clear();
    ++revision_;
    return {};
}

const std::vector<std::string>& PrototypeDocument::own_properties() const {
    if (own_revision_ != revision_) {
        own_revision_ = revision_;
        namespace native = codec::native;
        own_ = native::own_property_paths(base_ ? *base_ : native::Table{}, native::prototype_table(definition_));
    }
    return own_;
}

const CommandRegistry& PrototypeDocument::commands() const {
    static const CommandRegistry registry = [] {
        CommandRegistry r;
        r.add("lights.edit", &LightCommand::read);
        return r;
    }();
    return registry;
}

void PrototypeDocument::apply(const LightChange& change, bool forward) {
    const std::optional<LightItem>& from = forward ? change.before : change.after;
    const std::optional<LightItem>& to = forward ? change.after : change.before;
    const LightItem* kind = from ? &*from : to ? &*to : nullptr;
    if (!kind) {
        return;
    }
    ++revision_;
    switch (kind->index()) {
    case 0:
        change_list(definition_.setup.lights, from, to, change.index);
        break;
    case 1:
        change_list(definition_.setup.beacons, from, to, change.index);
        break;
    case 2:
        change_list(definition_.setup.patterns, from, to, change.index);
        break;
    case 3:
        change_list(definition_.setup.groups, from, to, change.index);
        break;
    case 4:
        change_list(definition_.setup.surfaces, from, to, change.index);
        break;
    case 5:
        if (const auto* s = to ? std::get_if<LightSettings>(&*to) : nullptr) {
            definition_.setup.sync = s->sync;
            definition_.setup.blue_switch = s->blue_switch;
            definition_.setup.hidden = s->hidden;
        }
        break;
    case 6:
        change_list(definition_.setup.moves, from, to, change.index);
        break;
    case 7:
        change_list(definition_.lamps, from, to, change.index);
        break;
    case 9:
        if (const auto* item = to ? std::get_if<TreeItem>(&*to) : nullptr) {
            definition_.tree = item->tree;
        }
        break;
    default:
        change_property(*this, definition_.tree, from, to, change.index);
        break;
    }
}

} // namespace oe::editor
