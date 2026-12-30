#include "oe/webui/page_host.hpp"

#include "html.hpp"
#include "page_script.hpp"
#include "value.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/DataVariable.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace oe::webui {
namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

// --- What RmlUi asks of its surroundings ------------------------------------------------

struct System final : Rml::SystemInterface {
    double seconds = 0;
    std::function<void(const std::string&)> log;
    std::unordered_set<std::string> said; // a bad expression would repeat every frame

    double GetElapsedTime() override { return seconds; }
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
        if (type <= Rml::Log::LT_WARNING && log && said.size() < 512 && said.insert(message).second) {
            log(message);
        }
        return true;
    }
    void JoinPath(Rml::String& out, const Rml::String& document, const Rml::String& path) override {
        out = resolve_path(document, path);
    }
};

struct Files final : Rml::FileInterface {
    struct Opened {
        std::string data;
        std::size_t at = 0;
    };
    const PageServices* services = nullptr;

    Rml::FileHandle Open(const Rml::String& path) override {
        auto data = services->read(resolve_path({}, path));
        if (!data) {
            return 0;
        }
        std::string text = path.ends_with("css") ? translate_css(*data) : std::move(*data);
        return reinterpret_cast<Rml::FileHandle>(new Opened{std::move(text), 0});
    }
    void Close(Rml::FileHandle f) override { delete file(f); }
    std::size_t Read(void* buffer, std::size_t size, Rml::FileHandle f) override {
        const std::size_t n = std::min(size, file(f)->data.size() - file(f)->at);
        std::memcpy(buffer, file(f)->data.data() + file(f)->at, n);
        file(f)->at += n;
        return n;
    }
    bool Seek(Rml::FileHandle f, long offset, int origin) override {
        const auto size = static_cast<long>(file(f)->data.size());
        const long base = origin == SEEK_SET ? 0 : origin == SEEK_CUR ? static_cast<long>(file(f)->at) : size;
        if (base + offset < 0 || base + offset > size) {
            return false;
        }
        file(f)->at = static_cast<std::size_t>(base + offset);
        return true;
    }
    std::size_t Tell(Rml::FileHandle f) override { return file(f)->at; }

  private:
    static Opened* file(Rml::FileHandle f) { return reinterpret_cast<Opened*>(f); }
};

// RmlUi's colours are premultiplied, the interface's are not.
std::uint8_t unmultiply(unsigned c, unsigned a) {
    return static_cast<std::uint8_t>(a == 0 ? 0u : std::min(255u, (c * 255u + a / 2) / a));
}

struct Painter final : Rml::RenderInterface {
    struct Geometry {
        std::vector<render::UiVertex> vertices;
        std::vector<int> indices;
        bool repeat = false; // a tiled picture: texture coordinates beyond 0..1
    };
    const PageServices* services = nullptr;
    render::UiDrawList* list = nullptr;
    bool scissor = false;
    render::UiRect clip;

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override {
        auto* g = new Geometry;
        g->vertices.reserve(vertices.size());
        for (const Rml::Vertex& v : vertices) {
            const unsigned a = v.colour.alpha;
            const std::uint32_t color = static_cast<std::uint32_t>(unmultiply(v.colour.red, a)) |
                                        static_cast<std::uint32_t>(unmultiply(v.colour.green, a)) << 8 |
                                        static_cast<std::uint32_t>(unmultiply(v.colour.blue, a)) << 16 | a << 24;
            g->vertices.push_back({v.position.x, v.position.y, v.tex_coord.x, v.tex_coord.y, color});
            g->repeat = g->repeat || v.tex_coord.x > 1.001f || v.tex_coord.y > 1.001f || v.tex_coord.x < -0.001f ||
                        v.tex_coord.y < -0.001f;
        }
        g->indices.assign(indices.begin(), indices.end());
        return reinterpret_cast<Rml::CompiledGeometryHandle>(g);
    }
    void ReleaseGeometry(Rml::CompiledGeometryHandle g) override { delete reinterpret_cast<Geometry*>(g); }

    void RenderGeometry(Rml::CompiledGeometryHandle handle, Rml::Vector2f move, Rml::TextureHandle texture) override {
        if (!list) {
            return;
        }
        const Geometry& g = *reinterpret_cast<const Geometry*>(handle);
        const auto id = static_cast<std::uint32_t>(texture);
        const std::size_t first = list->indices.size();
        // Whole if nothing sticks out of the clip rectangle, else triangle by triangle.
        bool inside = true;
        if (scissor) {
            for (const render::UiVertex& v : g.vertices) {
                const float x = v.x + move.x, y = v.y + move.y;
                if (x < clip.x0 || x > clip.x1 || y < clip.y0 || y > clip.y1) {
                    inside = false;
                    break;
                }
            }
        }
        if (inside) {
            const auto base = static_cast<std::uint32_t>(list->vertices.size());
            for (render::UiVertex v : g.vertices) {
                v.x += move.x;
                v.y += move.y;
                list->vertices.push_back(v);
            }
            for (const int i : g.indices) {
                list->indices.push_back(base + static_cast<std::uint32_t>(i));
            }
        } else {
            for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
                std::array<render::UiVertex, 3> t;
                for (std::size_t k = 0; k < 3; ++k) {
                    t[k] = g.vertices[static_cast<std::size_t>(g.indices[i + k])];
                    t[k].x += move.x;
                    t[k].y += move.y;
                }
                cut(t);
            }
        }
        const auto count = static_cast<std::uint32_t>(list->indices.size() - first);
        if (count == 0) {
            return;
        }
        if (list->batches.empty() || list->batches.back().texture != id ||
            list->batches.back().repeat != g.repeat) {
            list->batches.push_back({id, g.repeat, static_cast<std::uint32_t>(first), 0});
        }
        list->batches.back().index_count += count;
    }

    Rml::TextureHandle LoadTexture(Rml::Vector2i& size, const Rml::String& source) override {
        const auto image = services->picture(resolve_path({}, source));
        if (!image || image->width == 0 || image->height == 0) {
            return 0;
        }
        size = {static_cast<int>(image->width), static_cast<int>(image->height)};
        return services->create_texture(image->width, image->height, image->rgba);
    }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i size) override {
        std::vector<std::uint8_t> rgba(source.begin(), source.end());
        for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
            for (std::size_t k = 0; k < 3; ++k) {
                rgba[i + k] = unmultiply(rgba[i + k], rgba[i + 3]);
            }
        }
        return services->create_texture(static_cast<std::uint32_t>(size.x), static_cast<std::uint32_t>(size.y), rgba);
    }
    void ReleaseTexture(Rml::TextureHandle t) override { services->destroy_texture(static_cast<std::uint32_t>(t)); }

    void EnableScissorRegion(bool enable) override { scissor = enable; }
    void SetScissorRegion(Rml::Rectanglei r) override {
        clip = {static_cast<float>(r.Left()), static_cast<float>(r.Top()), static_cast<float>(r.Right()),
                static_cast<float>(r.Bottom())};
    }

  private:
    static render::UiVertex between(const render::UiVertex& a, const render::UiVertex& b, float t) {
        render::UiVertex v;
        v.x = a.x + (b.x - a.x) * t;
        v.y = a.y + (b.y - a.y) * t;
        v.u = a.u + (b.u - a.u) * t;
        v.v = a.v + (b.v - a.v) * t;
        v.color = 0;
        for (int shift = 0; shift < 32; shift += 8) {
            const auto ca = static_cast<float>((a.color >> shift) & 0xff);
            const auto cb = static_cast<float>((b.color >> shift) & 0xff);
            v.color |= static_cast<std::uint32_t>(std::lround(ca + (cb - ca) * t)) << shift;
        }
        return v;
    }
    // A triangle cut at the four sides of `clip`: at most seven corners.
    void cut(const std::array<render::UiVertex, 3>& triangle) {
        std::array<render::UiVertex, 8> in{triangle[0], triangle[1], triangle[2]}, out;
        std::size_t n = 3;
        for (int side = 0; side < 4 && n > 0; ++side) {
            const auto depth = [&](const render::UiVertex& v) { // >= 0: inside
                return side == 0 ? v.x - clip.x0 : side == 1 ? clip.x1 - v.x : side == 2 ? v.y - clip.y0 : clip.y1 - v.y;
            };
            std::size_t m = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const render::UiVertex &a = in[i], &b = in[(i + 1) % n];
                const float da = depth(a), db = depth(b);
                if (da >= 0) {
                    out[m++] = a;
                }
                if ((da >= 0) != (db >= 0) && m < out.size()) {
                    out[m++] = between(a, b, da / (da - db));
                }
            }
            in = out;
            n = m;
        }
        if (n < 3) {
            return;
        }
        const auto base = static_cast<std::uint32_t>(list->vertices.size());
        list->vertices.insert(list->vertices.end(), in.begin(), in.begin() + static_cast<std::ptrdiff_t>(n));
        for (std::uint32_t i = 1; i + 1 < n; ++i) {
            list->indices.insert(list->indices.end(), {base, base + i, base + i + 1});
        }
    }
};

// --- Values in HTML expressions ---------------------------------------------------------

// Shows a Value of any kind to RmlUi, which asks a variable what it can do, not what it is.
struct AnyVariable final : Rml::VariableDefinition {
    bool written = false; // the HTML assigned something

    AnyVariable() : VariableDefinition(Rml::DataVariableType::Scalar) {}
    static Value& nothing() {
        static Value none;
        none = Value{}; // whatever was assigned to a missing member
        return none;
    }
    bool Get(void* p, Rml::Variant& out) override {
        const Value& v = *static_cast<const Value*>(p);
        switch (v.kind) {
        case Value::Kind::Bool: out = v.boolean; break;
        case Value::Kind::Number:
            if (v.number == std::floor(v.number) && std::abs(v.number) < 2e9) {
                out = static_cast<int>(v.number);
            } else {
                out = v.number;
            }
            break;
        case Value::Kind::Text: out = Rml::String(v.text); break;
        default: out = Rml::String(); break;
        }
        return true;
    }
    bool Set(void* p, const Rml::Variant& in) override {
        Value& v = *static_cast<Value*>(p);
        switch (in.GetType()) {
        case Rml::Variant::BOOL: v = Value::of(in.Get<bool>()); break;
        case Rml::Variant::STRING: v = Value::of(std::string(in.Get<Rml::String>())); break;
        default: v = Value::of(in.Get<double>()); break;
        }
        written = true;
        return true;
    }
    int Size(void* p) override { return static_cast<int>(static_cast<const Value*>(p)->items.size()); }
    Rml::DataVariable Child(void* p, const Rml::DataAddressEntry& at) override {
        Value& v = *static_cast<Value*>(p);
        if (at.index >= 0) {
            const auto i = static_cast<std::size_t>(at.index);
            return {this, i < v.items.size() ? &v.items[i] : &nothing()};
        }
        if (v.kind != Value::Kind::Object && v.kind != Value::Kind::Text && (at.name == "length" || at.name == "size")) {
            return Rml::MakeLiteralIntVariable(static_cast<int>(v.items.size()));
        }
        Value* member = v.find(at.name);
        return {this, member ? member : &nothing()};
    }
};

Value value_of(const Rml::Variant& v) {
    switch (v.GetType()) {
    case Rml::Variant::NONE: return {};
    case Rml::Variant::BOOL: return Value::of(v.Get<bool>());
    case Rml::Variant::STRING: return Value::of(std::string(v.Get<Rml::String>()));
    default: return Value::of(v.Get<double>());
    }
}

Value value_of(const model::UiField& f) {
    switch (f.type) {
    case model::UiValueType::Bool: return Value::of(f.integer != 0);
    case model::UiValueType::Text: return Value::of(f.text);
    case model::UiValueType::Float: return Value::of(static_cast<double>(f.number));
    case model::UiValueType::Int: break;
    }
    return Value::of(static_cast<double>(f.integer));
}

// Every place where `now` differs from `was`, as deep as both have the same shape.
template <class Found>
void differences(const Value& was, const Value& now, std::vector<std::string>& path, const Found& found) {
    if (was == now) {
        return;
    }
    if (was.kind == now.kind && was.kind == Value::Kind::Object && was.members.size() == now.members.size()) {
        for (std::size_t i = 0; i < now.members.size(); ++i) {
            path.push_back(now.members[i].name);
            differences(was.members[i].value, now.members[i].value, path, found);
            path.pop_back();
        }
    } else if (was.kind == now.kind && was.kind == Value::Kind::Array && was.items.size() == now.items.size()) {
        for (std::size_t i = 0; i < now.items.size(); ++i) {
            path.push_back(std::to_string(i));
            differences(was.items[i], now.items[i], path, found);
            path.pop_back();
        }
    } else {
        found(path, now);
    }
}

constexpr int kSoundsPerSecond = 10;      // of a page
constexpr std::size_t kSoundsAtOnce = 16; // of a page

bool g_running = false; // RmlUi's state is global

} // namespace

// --- The host ---------------------------------------------------------------------------

struct Page {
    std::uint32_t id = 0;
    std::string path, model;
    Rml::ElementDocument* document = nullptr;
    std::unique_ptr<PageScript> script;
    Rml::DataModelHandle handle;
    std::map<std::string, std::unique_ptr<Value>> variables; // what the HTML sees, by name ("data" too)
    std::map<std::string, Value> known;                       // the same as the script last gave it
    std::vector<model::UiRow> rows;
    std::vector<std::uint32_t> sounds; // the last ones started, stopped with the page
    double sound_second = -1;          // sounds started since then
    int sound_count = 0;
    std::unordered_set<std::string> late; // state added after the page was loaded, reported once
    bool visible = false;
    bool data_changed = false;
};

struct PageHost::Impl {
    PageServices services;
    std::vector<PageFont> fonts;
    System system;
    Files files;
    Painter painter;
    AnyVariable any;
    Rml::Context* context = nullptr;
    std::map<std::uint32_t, std::unique_ptr<Page>> pages;
    std::unordered_set<std::uint32_t> failed;
    std::vector<PageAction>* out = nullptr;
    std::shared_ptr<const model::ScriptUiView> seen;
    std::uint32_t last_note = 0;
    std::uint32_t next_sound = 1;
    bool left = false, right = false, away = false;
    bool dragging = false; // a button went down outside the pages and is still held
    PageStats stats;

    void log(const Page& page, const std::string& text) {
        if (services.log) {
            services.log(page.path + ": " + text);
        }
    }

    // The rows of one table as the script and the HTML see them; "" gives the plain values.
    static Value table_of(const std::vector<model::UiRow>& rows, const std::string& table) {
        Value list;
        list.kind = Value::Kind::Array;
        for (const model::UiRow& r : rows) {
            if (r.table != table) {
                continue;
            }
            Value row;
            row.kind = Value::Kind::Object;
            row.members.push_back({"id", Value::of(static_cast<double>(r.row))});
            for (const model::UiField& f : r.fields) {
                if (f.name != "id") {
                    row.members.push_back({f.name, value_of(f)});
                }
            }
            list.items.push_back(std::move(row));
        }
        return list;
    }

    // Takes the page's rows from the view and hands the changed tables on.
    void take_rows(Page& page, const std::vector<model::UiRow>& rows) {
        if (rows == page.rows) {
            return;
        }
        std::vector<std::string> tables;
        for (const auto* list : {&std::as_const(page.rows), &rows}) {
            for (const model::UiRow& r : *list) {
                if (std::find(tables.begin(), tables.end(), r.table) == tables.end()) {
                    tables.push_back(r.table);
                }
            }
        }
        Value& data = *page.variables["data"];
        const auto put = [&](const std::string& name, Value v, bool table) {
            page.script->set_data(name, v, table);
            if (Value* member = data.find(name)) {
                *member = std::move(v);
            } else {
                data.members.push_back({name, std::move(v)});
            }
        };
        for (const std::string& table : tables) {
            Value now = table_of(rows, table);
            if (now == table_of(page.rows, table)) {
                continue;
            }
            if (!table.empty()) {
                put(table, std::move(now), true);
                continue;
            }
            for (const Value& row : now.items) {
                for (const Member& m : row.members) {
                    const Value* old = data.find(m.name);
                    if (m.name != "id" && (!old || !(*old == m.value))) {
                        put(m.name, m.value, false);
                    }
                }
            }
        }
        page.rows = rows;
        page.data_changed = true;
    }

    // What the script's state is now, to the HTML.
    void show_state(Page& page) {
        if (page.data_changed) {
            page.data_changed = false;
            page.handle.DirtyVariable("data");
        }
        if (!page.script->changed()) {
            return;
        }
        for (Member& m : page.script->state().members) {
            const auto v = page.variables.find(m.name);
            if (v == page.variables.end() || m.name == "data") {
                if (page.late.insert(m.name).second) {
                    log(page, "'" + m.name + "' is not shown: give it a first value in oe.state()");
                }
                continue;
            }
            Value& known = page.known[m.name];
            if (known == m.value) {
                continue;
            }
            *v->second = m.value;
            known = std::move(m.value);
            page.handle.DirtyVariable(m.name);
        }
    }

    // What the HTML assigned (open = !open, a data-value field), to the script.
    void take_assignments() {
        if (!any.written) {
            return;
        }
        any.written = false;
        for (auto& [id, page] : pages) {
            for (auto& [name, known] : page->known) {
                std::vector<std::string> path{name};
                Value now = *page->variables[name];
                differences(known, now, path, [&](const auto& where, const Value& value) {
                    page->script->set_state(where, value);
                });
                known = std::move(now);
            }
        }
    }

    void load(const model::Widget& w, const std::vector<model::UiRow>& rows, double seconds) {
        auto made = std::make_unique<Page>();
        Page& page = *made;
        page.id = w.id;
        page.path = resolve_path({}, w.icon);
        page.model = "page" + std::to_string(w.id);
        const auto html = services.read(page.path);
        if (!html) {
            log(page, "no such page");
            failed.insert(w.id);
            return;
        }
        const PreparedPage prepared = prepare_page(*html, page.path, page.model, services.read);
        for (const std::string& problem : prepared.problems) {
            log(page, problem);
        }
        page.script = std::make_unique<PageScript>(
            [this, &page](const std::string& line) { log(page, line); },
            [this, id = w.id](std::uint32_t request, std::string name, std::vector<model::UiField> arguments) {
                if (out) {
                    out->push_back({id, request, std::move(name), std::move(arguments)});
                }
            },
            [this, &page](const std::string& file, float volume, bool loop) { return play(page, file, volume, loop); },
            [this, &page](std::uint32_t sound) {
                if (services.stop && std::erase(page.sounds, sound) > 0) {
                    services.stop(sound);
                }
            });
        page.script->tick(seconds);
        page.variables["data"] = std::make_unique<Value>();
        page.variables["data"]->kind = Value::Kind::Object;
        take_rows(page, rows); // the script finds its data when it starts
        for (const PageScriptSource& s : prepared.scripts) {
            page.script->run(s.code, s.name);
        }

        Rml::DataModelConstructor model = context->CreateDataModel(page.model, nullptr, true);
        for (Member& m : page.script->state().members) {
            if (m.name != "data") {
                page.variables[m.name] = std::make_unique<Value>(m.value);
                page.known[m.name] = std::move(m.value);
            }
        }
        for (const auto& [name, value] : page.variables) {
            model.BindCustomDataVariable(name, Rml::DataVariable(&any, value.get()));
        }
        for (const std::string& name : page.script->functions()) {
            model.BindEventCallback(name, [&page, name](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) {
                std::vector<Value> arguments;
                for (const Rml::Variant& v : a) {
                    arguments.push_back(value_of(v));
                }
                page.script->call(name, arguments);
            });
        }
        page.handle = model.GetModelHandle();
        page.document = context->LoadDocumentFromMemory(prepared.markup, page.path);
        if (!page.document) {
            log(page, "the page cannot be shown");
            context->RemoveDataModel(page.model);
            failed.insert(w.id);
            return;
        }
        pages.emplace(w.id, std::move(made));
    }

    // The number of the sound, 0 if it does not start.
    std::uint32_t play(Page& page, const std::string& file, float volume, bool loop) {
        if (system.seconds >= page.sound_second + 1) {
            page.sound_second = system.seconds;
            page.sound_count = 0;
        }
        if (!services.play || ++page.sound_count > kSoundsPerSecond) {
            return 0;
        }
        const std::uint32_t sound = next_sound++;
        if (page.sounds.size() >= kSoundsAtOnce) { // the oldest has most likely ended
            services.stop(page.sounds.front());
            page.sounds.erase(page.sounds.begin());
        }
        page.sounds.push_back(sound);
        services.play(sound, resolve_path(page.path, file), volume, loop);
        return sound;
    }

    void unload(std::uint32_t id) {
        const auto it = pages.find(id);
        if (it == pages.end()) {
            return;
        }
        for (const std::uint32_t sound : it->second->sounds) {
            services.stop(sound);
        }
        context->RemoveDataModel(it->second->model); // before the values it points to
        context->UnloadDocument(it->second->document);
        pages.erase(it);
    }

    void show(std::uint32_t id, bool visible) {
        const auto it = pages.find(id);
        if (it == pages.end() || it->second->visible == visible) {
            return;
        }
        it->second->visible = visible;
        if (visible) {
            it->second->document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
        } else {
            it->second->document->Hide();
        }
    }

    void take_view(const model::ScriptUiView& view, double seconds) {
        std::unordered_map<std::uint32_t, std::vector<model::UiRow>> rows;
        for (const model::UiRow& r : view.rows) {
            rows[r.document].push_back(r);
        }
        std::unordered_set<std::uint32_t> present;
        for (const model::Widget& w : view.widgets) {
            if (w.kind != model::WidgetKind::Document) {
                continue;
            }
            present.insert(w.id);
            if (const auto it = pages.find(w.id); it != pages.end()) {
                take_rows(*it->second, rows[w.id]);
            } else if (!failed.contains(w.id)) {
                load(w, rows[w.id], seconds);
            }
            show(w.id, w.visible);
        }
        std::vector<std::uint32_t> gone;
        for (const auto& [id, page] : pages) {
            if (id != kOwnPage && !present.contains(id)) {
                gone.push_back(id);
            }
        }
        for (const std::uint32_t id : gone) {
            unload(id);
        }
        std::erase_if(failed, [&](std::uint32_t id) { return id != kOwnPage && !present.contains(id); });
        for (const model::UiNote& n : view.notes) {
            const auto page = pages.find(n.document);
            if (n.id <= last_note) {
                continue;
            }
            last_note = n.id;
            if (page == pages.end()) {
                continue;
            }
            if (n.request != 0) {
                page->second->script->answer(n.request, n.ok, n.text);
            } else {
                page->second->script->event(n.name, n.value, n.text);
            }
        }
    }

    Rml::Element* field() const { // the text field with the keyboard
        Rml::Element* e = context ? context->GetFocusElement() : nullptr;
        if (!e) {
            return nullptr;
        }
        const Rml::String type = e->GetAttribute<Rml::String>("type", "text");
        const bool text = e->GetTagName() == "textarea" ||
                          (e->GetTagName() == "input" && (type == "text" || type == "password"));
        return text ? e : nullptr;
    }

    void take_input(const PageInput& in) {
        const int modifiers = (in.shift ? Rml::Input::KM_SHIFT : 0) | (in.ctrl ? Rml::Input::KM_CTRL : 0);
        if (!in.enabled) {
            if (!away) {
                away = true;
                context->ProcessMouseLeave();
            }
            if (Rml::Element* e = field()) {
                e->Blur();
            }
            left = in.left_down;
            right = in.right_down;
            dragging = false;
            return;
        }
        away = false;
        context->ProcessMouseMove(static_cast<int>(in.mouse_x), static_cast<int>(in.mouse_y), modifiers);
        const auto button = [&](int index, bool down, bool& was) {
            if (down == was) {
                return;
            }
            was = down;
            dragging = down ? dragging || !context->IsMouseInteracting() : dragging && (in.left_down || in.right_down);
            if (!down) {
                context->ProcessMouseButtonUp(index, modifiers);
            } else if (context->IsMouseInteracting()) {
                context->ProcessMouseButtonDown(index, modifiers);
            } else if (Rml::Element* e = field()) { // a click into the world ends typing
                e->Blur();
            }
        };
        button(0, in.left_down, left);
        button(1, in.right_down, right);
        if (in.wheel != 0 && context->IsMouseInteracting()) {
            context->ProcessMouseWheel(Rml::Vector2f(0, -in.wheel), modifiers);
        }
        if (field()) {
            using Kind = model::TextInputEvent::Kind;
            const auto press = [&](Rml::Input::KeyIdentifier key) {
                context->ProcessKeyDown(key, modifiers);
                context->ProcessKeyUp(key, modifiers);
            };
            for (const model::TextInputEvent& e : in.typed) {
                switch (e.kind) {
                case Kind::Text: context->ProcessTextInput(Rml::String(e.text)); break;
                case Kind::Backspace: press(Rml::Input::KI_BACK); break;
                case Kind::Delete: press(Rml::Input::KI_DELETE); break;
                case Kind::Left: press(Rml::Input::KI_LEFT); break;
                case Kind::Right: press(Rml::Input::KI_RIGHT); break;
                case Kind::Home: press(Rml::Input::KI_HOME); break;
                case Kind::End: press(Rml::Input::KI_END); break;
                case Kind::Commit: press(Rml::Input::KI_RETURN); break;
                case Kind::Cancel:
                    if (Rml::Element* f = field()) {
                        f->Blur();
                    }
                    break;
                }
            }
        }
        for (const std::string& key : in.keys) {
            for (auto& [id, page] : pages) {
                page->script->key(key);
            }
        }
    }
};

PageHost::PageHost(PageServices services, std::vector<PageFont> fonts) : impl_(std::make_unique<Impl>()) {
    if (g_running) {
        return;
    }
    Impl& s = *impl_;
    s.services = std::move(services);
    s.fonts = std::move(fonts);
    s.system.log = s.services.log;
    s.files.services = s.painter.services = &s.services;
    Rml::SetSystemInterface(&s.system);
    Rml::SetFileInterface(&s.files);
    Rml::SetRenderInterface(&s.painter);
    if (!Rml::Initialise()) {
        return;
    }
    g_running = true;
    for (const PageFont& f : s.fonts) {
        Rml::LoadFontFace(Rml::Span<const Rml::byte>(f.data.data(), f.data.size()), f.family,
                          Rml::Style::FontStyle::Normal,
                          f.bold ? Rml::Style::FontWeight::Bold : Rml::Style::FontWeight::Normal, !f.bold);
    }
    s.context = Rml::CreateContext("pages", Rml::Vector2i(1, 1));
}

PageHost::~PageHost() {
    if (!impl_->context) {
        return;
    }
    while (!impl_->pages.empty()) {
        impl_->unload(impl_->pages.begin()->first);
    }
    Rml::Shutdown(); // gives the textures back
    g_running = false;
}

bool PageHost::ok() const {
    return impl_->context != nullptr;
}

void PageHost::set_own_page(const std::string& path, const std::vector<model::UiRow>& rows, bool visible) {
    Impl& s = *impl_;
    if (!s.context || s.failed.contains(kOwnPage)) {
        return;
    }
    if (const auto it = s.pages.find(kOwnPage); it != s.pages.end()) {
        if (visible) { // nobody sees the others; they come with the next rows
            s.take_rows(*it->second, rows);
        }
    } else if (visible) {
        model::Widget w;
        w.id = kOwnPage;
        w.icon = path;
        s.load(w, rows, s.system.seconds);
        if (const auto made = s.pages.find(kOwnPage); made != s.pages.end()) {
            made->second->document->PushToBack();
        }
    }
    s.show(kOwnPage, visible);
}

void PageHost::update(const std::shared_ptr<const model::ScriptUiView>& view, const PageInput& input, float width,
                      float height, float scale, double seconds, std::vector<PageAction>& out) {
    Impl& s = *impl_;
    if (!s.context) {
        return;
    }
    const auto start = Clock::now();
    s.stats = {};
    s.out = &out;
    s.system.seconds = seconds;
    if (view && view != s.seen) {
        s.seen = view;
        s.take_view(*view, seconds);
    }
    if (!s.pages.empty()) {
        s.context->SetDimensions({static_cast<int>(width), static_cast<int>(height)});
        s.context->SetDensityIndependentPixelRatio(scale);
        for (auto& [id, page] : s.pages) {
            page->script->tick(seconds);
        }
        s.take_input(input);
        s.take_assignments();
        for (auto& [id, page] : s.pages) {
            s.show_state(*page);
        }
        s.context->Update();
        for (auto& [id, page] : s.pages) {
            s.stats.script_ms += page->script->take_ms();
        }
    }
    s.stats.layout_ms = std::max(0.0, ms_since(start) - s.stats.script_ms);
    s.out = nullptr;
}

void PageHost::draw(render::UiDrawList& list) {
    if (!impl_->context || impl_->pages.empty()) {
        return;
    }
    impl_->painter.list = &list;
    impl_->context->Render();
    impl_->painter.list = nullptr;
}

bool PageHost::captures_mouse() const {
    return impl_->context && !impl_->away && !impl_->dragging && impl_->context->IsMouseInteracting();
}
bool PageHost::text_focused() const {
    return impl_->field() != nullptr;
}
std::size_t PageHost::size() const {
    return impl_->pages.size();
}
std::size_t PageHost::script_bytes() const {
    std::size_t bytes = 0;
    for (const auto& [id, page] : impl_->pages) {
        bytes += page->script->memory();
    }
    return bytes;
}
const PageStats& PageHost::stats() const {
    return impl_->stats;
}

} // namespace oe::webui
