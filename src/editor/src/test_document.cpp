#include "oe/editor/test_document.hpp"

#include <algorithm>

namespace oe::editor {
namespace {

using Marker = TestDocument::Marker;

constexpr std::string_view kMagic = "OETEST01";

void write_marker(ByteWriter& out, const Marker& m) {
    out.u64(m.id.value);
    out.text(m.name);
    out.f32(m.x);
    out.f32(m.y);
}

std::optional<Marker> read_marker(ByteReader& in) {
    const auto id = in.u64();
    auto name = read_text(in);
    const auto x = in.f32();
    const auto y = in.f32();
    if (!id || !*id || !name || !x || !y) {
        return std::nullopt;
    }
    return Marker{{*id}, std::move(*name), *x, *y};
}

// A name short enough for a history entry, not cut inside a UTF-8 character.
std::string short_name(const std::string& name) {
    constexpr std::size_t kMax = 40;
    if (name.size() <= kMax) {
        return name;
    }
    std::size_t end = kMax;
    while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xc0) == 0x80) {
        --end;
    }
    return name.substr(0, end) + "...";
}

std::string part_of(ElementId id) {
    return "markers/" + to_string(id);
}

class AddMarker final : public CommandOf<TestDocument> {
  public:
    explicit AddMarker(Marker marker) : marker_(std::move(marker)) {}

    std::string_view type() const override { return "marker.add"; }
    std::string label() const override { return "Add " + short_name(marker_.name); }
    void parts(std::vector<std::string>& out) const override {
        out.emplace_back("list");
        out.push_back(part_of(marker_.id));
    }
    std::size_t bytes() const override { return sizeof(*this) + marker_.name.capacity(); }
    void write(ByteWriter& out) const override { write_marker(out, marker_); }

  private:
    void apply_to(TestDocument& d) override {
        d.insert(marker_);
        d.selection().set(marker_.id);
    }
    void revert_in(TestDocument& d) override {
        d.erase(marker_.id);
        d.selection().remove(marker_.id);
    }
    Marker marker_;
};

class RemoveMarker final : public CommandOf<TestDocument> {
  public:
    explicit RemoveMarker(Marker marker) : marker_(std::move(marker)) {}

    std::string_view type() const override { return "marker.remove"; }
    std::string label() const override { return "Delete " + short_name(marker_.name); }
    void parts(std::vector<std::string>& out) const override {
        out.emplace_back("list");
        out.push_back(part_of(marker_.id));
    }
    std::size_t bytes() const override { return sizeof(*this) + marker_.name.capacity(); }
    void write(ByteWriter& out) const override { write_marker(out, marker_); }

  private:
    void apply_to(TestDocument& d) override {
        d.erase(marker_.id);
        d.selection().remove(marker_.id);
    }
    void revert_in(TestDocument& d) override { d.insert(marker_); }
    Marker marker_;
};

class MoveMarker final : public CommandOf<TestDocument> {
  public:
    MoveMarker(ElementId id, float from_x, float from_y, float to_x, float to_y)
        : id_(id), from_x_(from_x), from_y_(from_y), to_x_(to_x), to_y_(to_y) {}

    std::string_view type() const override { return "marker.move"; }
    std::string label() const override { return "Move marker"; }
    bool merge(const Command& next) override {
        const auto* move = dynamic_cast<const MoveMarker*>(&next);
        if (!move || move->id_ != id_) {
            return false;
        }
        to_x_ = move->to_x_;
        to_y_ = move->to_y_;
        return true;
    }
    void parts(std::vector<std::string>& out) const override { out.push_back(part_of(id_)); }
    std::size_t bytes() const override { return sizeof(*this); }
    void write(ByteWriter& out) const override {
        out.u64(id_.value);
        out.f32(from_x_);
        out.f32(from_y_);
        out.f32(to_x_);
        out.f32(to_y_);
    }

  private:
    void apply_to(TestDocument& d) override { place(d, to_x_, to_y_); }
    void revert_in(TestDocument& d) override { place(d, from_x_, from_y_); }
    void place(TestDocument& d, float x, float y) const {
        if (Marker* m = d.edit(id_)) {
            m->x = x;
            m->y = y;
        }
    }
    ElementId id_;
    float from_x_, from_y_, to_x_, to_y_;
};

class RenameMarker final : public CommandOf<TestDocument> {
  public:
    RenameMarker(ElementId id, std::string from, std::string to)
        : id_(id), from_(std::move(from)), to_(std::move(to)) {}

    std::string_view type() const override { return "marker.rename"; }
    std::string label() const override { return "Rename to " + short_name(to_); }
    void parts(std::vector<std::string>& out) const override { out.push_back(part_of(id_)); }
    std::size_t bytes() const override { return sizeof(*this) + from_.capacity() + to_.capacity(); }
    void write(ByteWriter& out) const override {
        out.u64(id_.value);
        out.text(from_);
        out.text(to_);
    }

  private:
    void apply_to(TestDocument& d) override { set(d, to_); }
    void revert_in(TestDocument& d) override { set(d, from_); }
    void set(TestDocument& d, const std::string& name) const {
        if (Marker* m = d.edit(id_)) {
            m->name = name;
        }
    }
    ElementId id_;
    std::string from_, to_;
};

CommandRegistry make_registry() {
    CommandRegistry r;
    r.add("marker.add", [](ByteReader& in) -> std::unique_ptr<Command> {
        auto m = read_marker(in);
        return m ? std::make_unique<AddMarker>(std::move(*m)) : nullptr;
    });
    r.add("marker.remove", [](ByteReader& in) -> std::unique_ptr<Command> {
        auto m = read_marker(in);
        return m ? std::make_unique<RemoveMarker>(std::move(*m)) : nullptr;
    });
    r.add("marker.move", [](ByteReader& in) -> std::unique_ptr<Command> {
        const auto id = in.u64();
        const auto fx = in.f32(), fy = in.f32(), tx = in.f32(), ty = in.f32();
        if (!id || !fx || !fy || !tx || !ty) {
            return nullptr;
        }
        return std::make_unique<MoveMarker>(ElementId{*id}, *fx, *fy, *tx, *ty);
    });
    r.add("marker.rename", [](ByteReader& in) -> std::unique_ptr<Command> {
        const auto id = in.u64();
        auto from = read_text(in);
        auto to = read_text(in);
        if (!id || !from || !to) {
            return nullptr;
        }
        return std::make_unique<RenameMarker>(ElementId{*id}, std::move(*from), std::move(*to));
    });
    return r;
}

auto lower(const std::vector<Marker>& markers, ElementId id) {
    return std::lower_bound(markers.begin(), markers.end(), id,
                            [](const Marker& m, ElementId v) { return m.id < v; });
}

} // namespace

Bytes TestDocument::write() const {
    ByteWriter out;
    out.bytes({reinterpret_cast<const std::uint8_t*>(kMagic.data()), kMagic.size()});
    out.u32(static_cast<std::uint32_t>(markers_.size()));
    for (const auto& m : markers_) {
        write_marker(out, m);
    }
    return out.take();
}

Result<void> TestDocument::read(ByteView data) {
    ByteReader in(data);
    const auto magic = in.bytes(kMagic.size());
    const auto count = in.u32();
    if (!magic || !count ||
        std::string_view(reinterpret_cast<const char*>(magic->data()), magic->size()) != kMagic) {
        return make_error("not a test document");
    }
    std::vector<Marker> markers;
    for (std::uint32_t i = 0; i < *count; ++i) {
        auto m = read_marker(in);
        if (!m || (!markers.empty() && !(markers.back().id < m->id))) {
            return make_error("the test document is damaged");
        }
        markers.push_back(std::move(*m));
    }
    if (!in.at_end()) {
        return make_error("the test document is damaged");
    }
    markers_ = std::move(markers);
    selection().clear();
    return {};
}

const CommandRegistry& TestDocument::commands() const {
    static const CommandRegistry registry = make_registry();
    return registry;
}

const Marker* TestDocument::find(ElementId id) const {
    const auto at = lower(markers_, id);
    return at != markers_.end() && at->id == id ? &*at : nullptr;
}

Marker* TestDocument::edit(ElementId id) {
    return const_cast<Marker*>(find(id));
}

void TestDocument::insert(Marker marker) {
    const auto at = lower(markers_, marker.id);
    if (at == markers_.end() || at->id != marker.id) {
        markers_.insert(at, std::move(marker));
    }
}

void TestDocument::erase(ElementId id) {
    const auto at = lower(markers_, id);
    if (at != markers_.end() && at->id == id) {
        markers_.erase(at);
    }
}

std::unique_ptr<Command> add_marker(Marker marker) {
    return std::make_unique<AddMarker>(std::move(marker));
}

std::unique_ptr<Command> remove_marker(const TestDocument& document, ElementId id) {
    const Marker* m = document.find(id);
    return m ? std::make_unique<RemoveMarker>(*m) : nullptr;
}

std::unique_ptr<Command> move_marker(const TestDocument& document, ElementId id, float x, float y) {
    const Marker* m = document.find(id);
    return m ? std::make_unique<MoveMarker>(id, m->x, m->y, x, y) : nullptr;
}

std::unique_ptr<Command> rename_marker(const TestDocument& document, ElementId id, std::string name) {
    const Marker* m = document.find(id);
    return m ? std::make_unique<RenameMarker>(id, m->name, std::move(name)) : nullptr;
}

} // namespace oe::editor
