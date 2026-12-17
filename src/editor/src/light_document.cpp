#include "oe/editor/light_document.hpp"

#include "oe/codec/native/lights.hpp"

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

class LightCommand final : public CommandOf<LightDocument> {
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
    void apply_to(LightDocument& document) override {
        for (const LightChange& c : changes_) {
            document.apply(c, true);
        }
    }
    void revert_in(LightDocument& document) override {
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

} // namespace

std::string light_sidecar_path(std::string_view prototype) {
    return codec::native::light_setup_path(prototype);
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

Bytes LightDocument::write() const {
    const std::string text = codec::native::write_light_setup(setup_);
    return Bytes(text.begin(), text.end());
}

Result<void> LightDocument::read(ByteView data) {
    auto file = codec::native::read_light_setup(
        std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
    if (!file) {
        return file.error();
    }
    setup_ = std::move(file->setup);
    warnings_ = std::move(file->warnings);
    selection().clear();
    ++revision_;
    return {};
}

const CommandRegistry& LightDocument::commands() const {
    static const CommandRegistry registry = [] {
        CommandRegistry r;
        r.add("lights.edit", &LightCommand::read);
        return r;
    }();
    return registry;
}

void LightDocument::apply(const LightChange& change, bool forward) {
    const std::optional<LightItem>& from = forward ? change.before : change.after;
    const std::optional<LightItem>& to = forward ? change.after : change.before;
    const LightItem* kind = from ? &*from : to ? &*to : nullptr;
    if (!kind) {
        return;
    }
    ++revision_;
    switch (kind->index()) {
    case 0:
        change_list(setup_.lights, from, to, change.index);
        break;
    case 1:
        change_list(setup_.beacons, from, to, change.index);
        break;
    case 2:
        change_list(setup_.patterns, from, to, change.index);
        break;
    case 3:
        change_list(setup_.groups, from, to, change.index);
        break;
    case 4:
        change_list(setup_.surfaces, from, to, change.index);
        break;
    case 5:
        if (const auto* s = to ? std::get_if<LightSettings>(&*to) : nullptr) {
            setup_.sync = s->sync;
            setup_.blue_switch = s->blue_switch;
            setup_.hidden = s->hidden;
        }
        break;
    default:
        change_list(setup_.moves, from, to, change.index);
        break;
    }
}

} // namespace oe::editor
