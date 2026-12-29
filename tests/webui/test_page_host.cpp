// HTML pages of mods without a GPU (oe::webui): the example mod's desk, and pages that misbehave.
#include "oe/webui/page_host.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>

using namespace oe;

namespace {

std::string file_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

struct Fixture {
    std::map<std::string, std::string> files;
    std::string log;
    int textures = 0;
    std::vector<std::string> pictures, sounds; // asked for
    std::vector<std::uint32_t> stopped;
    double seconds = 100;
    std::shared_ptr<model::ScriptUiView> view = std::make_shared<model::ScriptUiView>();
    std::unique_ptr<webui::PageHost> host;
    webui::PageInput input;
    std::vector<webui::PageAction> actions;

    explicit Fixture(const std::string& html) {
        files["UI/a.html"] = html;
        webui::PageServices s;
        s.read = [this](const std::string& p) -> std::optional<std::string> {
            const auto it = files.find(p);
            return it != files.end() ? std::optional(it->second) : std::nullopt;
        };
        s.picture = [this](const std::string& path) -> std::optional<model::Image> {
            pictures.push_back(path);
            if (!path.ends_with(".png") && !path.ends_with(".dds")) {
                return std::nullopt;
            }
            model::Image image;
            image.width = 40;
            image.height = 20;
            image.rgba.assign(40 * 20 * 4, 255);
            return image;
        };
        s.play = [this](std::uint32_t id, const std::string& path, float volume, bool loop) {
            sounds.push_back(std::to_string(id) + " " + path + (volume < 1 ? " quiet" : "") + (loop ? " loop" : ""));
        };
        s.stop = [this](std::uint32_t id) { stopped.push_back(id); };
        s.create_texture = [this](std::uint32_t, std::uint32_t, std::span<const std::uint8_t>) {
            return static_cast<std::uint32_t>(++textures);
        };
        s.destroy_texture = [](std::uint32_t) {};
        s.log = [this](const std::string& line) { log += line + "\n"; };
        const std::string font =
            file_text(std::filesystem::path(OE_ENGINE_DATA_DIR) / "OpenEmery/UI/Fonts/SofiaSansSemiCondensed-Regular.ttf");
        std::vector<webui::PageFont> fonts;
        fonts.push_back({"Sofia Sans", false, {font.begin(), font.end()}});
        host = std::make_unique<webui::PageHost>(std::move(s), std::move(fonts));
        REQUIRE(host->ok());
        model::Widget w;
        w.id = 1;
        w.kind = model::WidgetKind::Document;
        w.icon = "mod:UI/a.html";
        view->widgets.push_back(w);
        input.mouse_x = input.mouse_y = 2000;
    }
    void row(const char* table, int number, std::vector<model::UiField> fields) {
        view->rows.push_back({static_cast<std::uint32_t>(view->rows.size() + 1), 1, table, number, std::move(fields)});
    }
    void frame() {
        seconds += 0.05;
        host->update(std::make_shared<model::ScriptUiView>(*view), input, 1920, 1080, 1, seconds, actions);
        input.typed.clear();
        input.keys.clear();
    }
    void click(float x, float y) {
        input.mouse_x = x;
        input.mouse_y = y;
        frame();
        input.left_down = true;
        frame();
        input.left_down = false;
        frame();
        frame();
    }
    render::UiDrawList draw() {
        render::UiDrawList list;
        host->draw(list);
        return list;
    }
};

model::UiField words(const char* name, const char* v) {
    return {name, model::UiValueType::Text, 0, 0, v};
}

constexpr const char* kButton = "<style>button { position: absolute; left: 100px; top: 100px; width: 200px; "
                                "height: 50px; }</style>";

} // namespace

TEST_CASE("webui: a click runs the page's function, asks the server and shows the answer") {
    Fixture f(std::string("<html><head>") + kButton + R"html(</head><body>
        <button data-event-click="go(7)">Go</button><p data-if="said">{{said}}</p>
        <script>
          const ui = oe.state({ said: "" });
          async function go(n) { const r = await oe.send("go", { unit: n, fast: true, name: "a" }); ui.said = r.error; }
        </script></body></html>)html");
    f.frame();
    CHECK_FALSE(f.host->captures_mouse()); // the page is empty there: the world gets the mouse
    f.click(150, 120);
    CHECK(f.host->captures_mouse());
    REQUIRE_MESSAGE(f.actions.size() == 1, f.log);
    CHECK(f.actions[0].document == 1);
    CHECK(f.actions[0].name == "go");
    REQUIRE(f.actions[0].arguments.size() == 3);
    CHECK(f.actions[0].arguments[0].integer == 7);
    CHECK(f.actions[0].arguments[1].type == model::UiValueType::Bool);

    const std::size_t before = f.draw().indices.size();
    f.view->notes.push_back({1, 1, f.actions[0].request, false, {}, "Already assigned", 0});
    f.frame();
    f.frame();
    CHECK(f.draw().indices.size() > before);
    CHECK_MESSAGE(f.log.empty(), f.log);
}

TEST_CASE("webui: HTML assignments and rows from the server reach the script") {
    Fixture f(std::string(kButton) + R"html(
        <button data-event-click="open = !open">Open</button><div data-for="u : shown">{{u.name}}</div>
        <script>
          const units = oe.table("units");
          const ui = oe.state({ open: false, shown: oe.computed(() => ui.open ? units.filter(u => u.id > 1) : []) });
          oe.on("report", () => oe.send("report", { open: ui.open, rows: ui.shown.length, crew: oe.data.crew }));
        </script>)html");
    f.row("units", 1, {words("name", "HLF 1")});
    f.row("units", 2, {words("name", "RTW 1")});
    f.row("", 0, {{"crew", model::UiValueType::Int, 6, 0, {}}});
    f.click(150, 120);
    f.row("units", 3, {words("name", "RTW 2")});
    f.view->notes.push_back({1, 1, 0, true, "report", {}, 0});
    f.frame();
    REQUIRE_MESSAGE(f.actions.size() == 1, f.log);
    CHECK(f.actions[0].arguments[0].integer == 1);
    CHECK(f.actions[0].arguments[1].integer == 2);
    CHECK(f.actions[0].arguments[2].integer == 6);
    f.frame(); // the same note again is not a second event
    CHECK(f.actions.size() == 1);
}

TEST_CASE("webui: a script that hangs is stopped and the game goes on") {
    Fixture f("<p>x</p><script>oe.every(0.05, () => { for (;;) {} });</script>");
    for (int i = 0; i < 12; ++i) {
        f.frame();
    }
    CHECK(f.log.find("stopped for good") != std::string::npos);
    const auto start = std::chrono::steady_clock::now();
    f.frame();
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(200));
}

TEST_CASE("webui: a page has no files, network or unlimited memory") {
    Fixture f(R"html(<p>x</p><script>
        const found = ["require", "process", "fetch", "XMLHttpRequest", "WebSocket", "std", "os", "Worker"]
            .filter(n => typeof globalThis[n] !== "undefined");
        oe.log("found:" + found.join());
        try { const a = []; for (;;) a.push("x".repeat(1 << 20) + a.length); } catch (e) { oe.log("full"); }
        import("std").then(() => oe.log("loaded"), () => oe.log("no modules"));
      </script>)html");
    f.frame();
    CHECK(f.log.find("found:\n") != std::string::npos);
    CHECK(f.log.find("loaded") == std::string::npos);
    CHECK(f.host->ok());
}

TEST_CASE("webui: text from players is never markup") {
    Fixture plain("<p>{{data.name}}</p>"), *f = &plain;
    f->row("", 0, {words("name", "<button>x</button>")});
    f->frame();
    f->frame();
    const auto shown = f->draw().indices.size();
    CHECK(shown >= 6 * 15); // the tags are drawn as letters, not made into a button
}

TEST_CASE("webui: broken pages say so and do not crash") {
    for (const char* html : {"", "<", "<div", "<div><p></div>", "</p></p>", "<p data-if=\"((\">x</p>",
                             "<script>let = ;</script>", "<div data-for=\"a : nothing.at.all\">{{a.b.c}}</div>",
                             "<style>p { color: </style><p>x", "<img src=\"missing.gif\">", "<p style=\"background: url(\">x</p>"}) {
        Fixture f(html);
        f.frame();
        f.frame();
        f.draw();
        CHECK(f.host->ok());
    }
}

TEST_CASE("webui: the example dispatch desk opens, filters and sends") {
    const std::filesystem::path mod = std::filesystem::path(OE_EXAMPLES_DIR) / "dispatch/UI/dispatch";
    Fixture f(file_text(mod / "index.html"));
    f.files["UI/style.css"] = file_text(mod / "style.css");
    f.files["UI/dispatch.js"] = file_text(mod / "dispatch.js");
    for (int i = 1; i <= 200; ++i) {
        f.row("units", i, {words("name", ("RTW " + std::to_string(i)).c_str()), words("call", "")});
    }
    f.row("calls", 4, {words("title", "Fire")});
    f.frame();
    CHECK(f.draw().empty());
    f.input.keys = {"dispatch_toggle"};
    f.frame();
    f.frame();
    CHECK_FALSE(f.draw().empty());
    CHECK_MESSAGE(f.log.empty(), f.log);
    CHECK(f.host->stats().script_ms < 100);
}

TEST_CASE("webui: every example page opens without a complaint") {
    const std::filesystem::path dir = std::filesystem::path(OE_EXAMPLES_DIR) / "pages/UI/pages";
    for (const char* name : {"garage.html", "patients.html", "weather.html", "messages.html"}) {
        CAPTURE(name);
        Fixture f(file_text(dir / name));
        f.files["UI/window.css"] = file_text(dir / "window.css");
        f.row("fleet", 1, {words("name", "HLF"), {"price", model::UiValueType::Int, 500, 0, {}}});
        f.row("patients", 2, {words("name", "Anna"), {"life", model::UiValueType::Int, 20, 0, {}}});
        f.row("", 0, {{"money", model::UiValueType::Int, 100, 0, {}}});
        f.frame();
        CHECK(f.draw().empty());
        f.view->notes.push_back({1, 1, 0, true, "open", "", 0});
        f.view->notes.push_back({2, 1, 0, true, "message", "Hello", 1});
        for (int i = 0; i < 10; ++i) {
            f.frame();
        }
        CHECK_FALSE(f.draw().empty());
        CHECK_MESSAGE(f.log.empty(), f.log);
    }
}

TEST_CASE("webui: pictures come from mod: paths, beside the page and from data") {
    Fixture f(R"html(<html><head><link rel="stylesheet" href="css/look.css"><style>
        /* a comment; with } signs */
        #a { width: 100px; height: 100px; background: #222 url('mod:Units/icon32px.png') center / cover no-repeat; }
        #b { width: 100px; height: 100px; background-image: url(tile.png); border: 1px solid #fff; }
      </style></head><body><img src="mod:UI/other/truck.png"><img src="near.png">
      <img data-attr-src="data.photo"><div id="a"></div><div id="b"></div><div id="c"></div>
      <div style="width: 10px; height: 10px; background-image: url(&quot;inline.png&quot;)"></div></body></html>)html");
    f.files["UI/css/look.css"] = "@media (min-width: 1px) { #c { width: 9px; height: 9px;\n background: url(../up.png) } }";
    f.row("", 0, {words("photo", "mod:Units/rtw.dds")});
    f.frame();
    f.frame();
    const render::UiDrawList list = f.draw();
    for (const char* path : {"UI/other/truck.png", "UI/near.png", "Units/rtw.dds", "Units/icon32px.png", "UI/tile.png",
                             "UI/up.png", "UI/inline.png"}) {
        CAPTURE(path);
        CHECK(std::find(f.pictures.begin(), f.pictures.end(), path) != f.pictures.end());
    }
    // Only the tiled ones repeat: #b, #c and the inline one, whose rule names no size.
    CHECK(std::any_of(list.batches.begin(), list.batches.end(), [](const auto& b) { return b.repeat; }));
    CHECK(std::any_of(list.batches.begin(), list.batches.end(), [](const auto& b) { return !b.repeat && b.texture; }));
    CHECK_MESSAGE(f.log.empty(), f.log);
}

TEST_CASE("webui: a page plays and stops sounds, a limited number") {
    Fixture f(R"html(<p>x</p><script>
        const id = oe.play("ring.ogg", { volume: 0.5, loop: true });
        oe.play("mod:Audio/a.wav");
        oe.on("stop", () => oe.stop(id));
        oe.on("flood", () => { for (let i = 0; i < 1000; ++i) oe.play("a.wav"); });
      </script>)html");
    f.frame();
    REQUIRE(f.sounds.size() == 2);
    CHECK(f.sounds[0] == "1 UI/ring.ogg quiet loop");
    CHECK(f.sounds[1] == "2 Audio/a.wav");
    f.view->notes.push_back({1, 1, 0, true, "stop", "", 0});
    f.frame();
    CHECK(f.stopped == std::vector<std::uint32_t>{1});
    f.view->notes.push_back({2, 1, 0, true, "flood", "", 0});
    f.frame();
    CHECK(f.sounds.size() <= 12);
    f.view->widgets.clear(); // the page is closed: what it still plays ends
    f.frame();
    CHECK(f.stopped.size() == f.sounds.size());
    CHECK_MESSAGE(f.log.empty(), f.log);
}

// Not run by ctest: oe_tests_webui --no-skip --test-case="webui: cost*"
TEST_CASE("webui: cost of the dispatch desk with 200 units" * doctest::skip()) {
    const std::filesystem::path mod = std::filesystem::path(OE_EXAMPLES_DIR) / "dispatch/UI/dispatch";
    Fixture f(file_text(mod / "index.html"));
    f.files["UI/style.css"] = file_text(mod / "style.css");
    f.files["UI/dispatch.js"] = file_text(mod / "dispatch.js");
    for (int i = 1; i <= 200; ++i) {
        f.row("units", i, {words("name", ("RTW " + std::to_string(i)).c_str()), words("call", ""),
                           {"moving", model::UiValueType::Bool, 0, 0, {}}});
    }
    const auto measure = [&](const char* what, int frames, const auto& each) {
        double script = 0, layout = 0, draw = 0, worst = 0;
        for (int i = 0; i < frames; ++i) {
            each(i);
            f.frame();
            const auto start = std::chrono::steady_clock::now();
            f.draw();
            const double d =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            script += f.host->stats().script_ms;
            layout += f.host->stats().layout_ms;
            draw += d;
            worst = std::max(worst, f.host->stats().script_ms + f.host->stats().layout_ms + d);
        }
        MESSAGE(what << ": script " << script / frames << " ms, layout " << layout / frames << ", draw "
                     << draw / frames << ", worst frame " << worst);
    };
    measure("load", 1, [](int) {});
    measure("closed", 500, [](int) {});
    f.input.keys = {"dispatch_toggle"};
    measure("opening", 1, [](int) {});
    measure("open, nothing changes", 500, [](int) {});
    measure("open, 1 unit changes every frame", 300,
            [&](int i) { f.view->rows[static_cast<std::size_t>(i % 200)].fields[2].integer ^= 1; });
    measure("open, all 200 change every frame", 100, [&](int) {
        for (model::UiRow& r : f.view->rows) {
            r.fields[2].integer ^= 1;
        }
    });
    MESSAGE("script memory " << static_cast<double>(f.host->script_bytes()) / (1 << 20) << " MB");
}
