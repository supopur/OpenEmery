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
#include <utility>
#include <vector>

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

// A page of cells: `cells` are "id:style" pairs; each says its id when it is clicked.
std::string grid_page(const std::string& css, const std::vector<std::pair<std::string, std::string>>& cells) {
    std::string html = "<html><head><style>#g { position: absolute; left: 100px; top: 100px; } " + css +
                       "</style></head><body><div id=\"g\">";
    for (const auto& [id, style] : cells) {
        html += "<div class=\"c\" style='" + style + "' data-event-click=\"hit('" + id + "')\"></div>";
    }
    return html + "</div><script>function hit(id) { oe.send('hit', { id }); }</script></body></html>";
}

// The cell at x, y of the grid; "" where there is none.
std::string cell_at(Fixture& f, float x, float y) {
    f.actions.clear();
    f.click(100 + x, 100 + y);
    return f.actions.empty() ? std::string() : f.actions[0].arguments[0].text;
}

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

TEST_CASE("webui: grid tracks, gaps, spans and rows made as needed") {
    Fixture f(grid_page("#g { display: grid; width: 500px; grid-template-columns: 100px 1fr 2fr; gap: 10px 20px; "
                        "grid-auto-rows: 40px; }",
                        {{"a", ""}, {"b", ""}, {"c", ""}, {"wide", "grid-column: 1 / span 2"},
                         {"d", ""}, {"last", "grid-column: 1 / -1"}}));
    f.frame(); // columns: 0-100, 120-240, 260-500; rows: 0-40, 50-90, 100-140
    CHECK(cell_at(f, 50, 20) == "a");
    CHECK(cell_at(f, 110, 20) == ""); // the gap
    CHECK(cell_at(f, 122, 20) == "b");
    CHECK(cell_at(f, 238, 20) == "b");
    CHECK(cell_at(f, 262, 20) == "c");
    CHECK(cell_at(f, 498, 38) == "c");
    CHECK(cell_at(f, 50, 45) == "");
    CHECK(cell_at(f, 110, 70) == "wide");
    CHECK(cell_at(f, 238, 88) == "wide");
    CHECK(cell_at(f, 262, 70) == "d");
    CHECK(cell_at(f, 250, 120) == "last");
    CHECK_MESSAGE(f.log.empty(), f.log);
}

TEST_CASE("webui: grid areas, named lines and items over each other") {
    Fixture f(grid_page("#g { display: grid; width: 300px; height: 200px; grid-template-columns: [left] 100px [mid] 1fr; "
                        "grid-template-rows: 50px 1fr; grid-template-areas: \"head head\" \"side main\"; }",
                        {{"main", "grid-area: main"}, {"head", "grid-area: head"}, {"side", "grid-area: side"},
                         {"over", "grid-row: 2; grid-column: mid; height: 20px"}}));
    f.frame();
    CHECK(cell_at(f, 50, 25) == "head");
    CHECK(cell_at(f, 250, 25) == "head");
    CHECK(cell_at(f, 50, 190) == "side");
    CHECK(cell_at(f, 200, 190) == "main");
    CHECK(cell_at(f, 200, 60) == "over"); // the later one is on top
    CHECK_MESSAGE(f.log.empty(), f.log);
}

TEST_CASE("webui: grid repeats as many columns as fit, flows by column and fills holes") {
    const std::vector<std::pair<std::string, std::string>> four = {{"a", ""}, {"b", ""}, {"c", ""}, {"d", ""}};
    SUBCASE("auto-fill") { // three of 103.3
        Fixture f(grid_page("#g { display: grid; width: 330px; gap: 10px; grid-auto-rows: 30px; "
                            "grid-template-columns: repeat(auto-fill, minmax(100px, 1fr)); }", four));
        f.frame();
        CHECK(cell_at(f, 329, 15) == "c");
        CHECK(cell_at(f, 50, 55) == "d");
        CHECK_MESSAGE(f.log.empty(), f.log);
    }
    SUBCASE("auto-fit") { // the empty six are gone
        Fixture f(grid_page("#g { display: grid; width: 1000px; grid-auto-rows: 30px; "
                            "grid-template-columns: repeat(auto-fit, minmax(100px, 1fr)); }", four));
        f.frame();
        CHECK(cell_at(f, 240, 15) == "a");
        CHECK(cell_at(f, 990, 15) == "d");
        CHECK_MESSAGE(f.log.empty(), f.log);
    }
    SUBCASE("by column") {
        Fixture f(grid_page("#g { display: grid; width: 200px; grid-template-rows: 30px 30px; "
                            "grid-auto-flow: column; grid-auto-columns: 50px; }", four));
        f.frame();
        CHECK(cell_at(f, 25, 45) == "b");
        CHECK(cell_at(f, 75, 15) == "c");
        CHECK_MESSAGE(f.log.empty(), f.log);
    }
    SUBCASE("dense") {
        Fixture f(grid_page("#g { display: grid; grid-template-columns: repeat(3, 50px); grid-auto-rows: 30px; "
                            "grid-auto-flow: row dense; }",
                            {{"a", ""}, {"three", "grid-column: span 3"}, {"b", ""}}));
        f.frame();
        CHECK(cell_at(f, 75, 15) == "b");
        CHECK_MESSAGE(f.log.empty(), f.log);
    }
}

TEST_CASE("webui: grid sizes tracks by their content and aligns items") {
    Fixture f(grid_page("#g { display: grid; width: 400px; grid-template-columns: auto 1fr auto; } "
                        ".c { height: 40px; }",
                        {{"a", "width: 60px"}, {"b", ""}, {"c", "width: 90px"},
                         {"end", "width: 20px; justify-self: end; grid-column: 2"},
                         {"tall", "height: 80px; grid-column: 3"},
                         {"mid", "grid-area: 2 / 1; height: 20px; align-self: center"}}));
    f.frame(); // columns 60, 250, 90; rows 40, 80
    CHECK(cell_at(f, 58, 20) == "a");
    CHECK(cell_at(f, 62, 20) == "b");
    CHECK(cell_at(f, 308, 20) == "b");
    CHECK(cell_at(f, 312, 20) == "c");
    CHECK(cell_at(f, 285, 60) == "");
    CHECK(cell_at(f, 295, 60) == "end");
    CHECK(cell_at(f, 350, 115) == "tall");
    CHECK(cell_at(f, 30, 60) == "");
    CHECK(cell_at(f, 30, 80) == "mid");
    CHECK(cell_at(f, 30, 95) == "");
    CHECK_MESSAGE(f.log.empty(), f.log);
}

TEST_CASE("webui: a grid in a grid, in a flexbox and shrunk to its content") {
    Fixture f("<html><head><style>.o { position: absolute; left: 100px; top: 100px; display: flex; } "
              ".g { display: grid; grid-template-columns: repeat(2, auto); gap: 10px; } .s { width: 50px; height: 30px; } "
              "</style></head><body><div class=\"o\"><div class=\"g\"><div class=\"s\"></div>"
              "<div class=\"g\"><div class=\"s\"></div><div class=\"s\" data-event-click=\"hit('in')\"></div></div>"
              "</div><div class=\"s\" data-event-click=\"hit('after')\"></div></div>"
              "<script>function hit(id) { oe.send('hit', { id }); }</script></body></html>");
    f.frame(); // 50 + 10 + (50 + 10 + 50), then the neighbour
    CHECK(cell_at(f, 122, 15) == "in");
    CHECK(cell_at(f, 168, 15) == "in");
    CHECK(cell_at(f, 172, 15) == "after");
    CHECK_MESSAGE(f.log.empty(), f.log);
}

TEST_CASE("webui: text in a grid breaks at words where the column is as narrow as it can be") {
    Fixture f("<html><head><style>#g { position: absolute; left: 100px; top: 100px; width: 400px; display: grid; "
              "grid-template-columns: min-content 1fr; } </style></head><body><div id=\"g\">"
              "<div data-event-click=\"hit('a')\">Ambulance Ambulance Ambulance</div>"
              "<div data-event-click=\"hit('b')\">Two words</div></div>"
              "<script>function hit(id) { oe.send('hit', { id }); }</script></body></html>");
    f.frame(); // three lines of 19.5
    CHECK(cell_at(f, 30, 50) == "a");
    CHECK(cell_at(f, 30, 70) == "");
    CHECK(cell_at(f, 110, 50) == "b");
    CHECK_MESSAGE(f.log.empty(), f.log);
}

TEST_CASE("webui: broken grids are reported and do not crash") {
    for (const char* css : {"grid-template-columns: 1fr 1fr) repeat(", "grid-template-columns: repeat(-3, 1fr)",
                            "grid-template-columns: repeat(auto-fill, 1fr)", "grid-template-columns: minmax(1fr, 2px)",
                            "grid-template-areas: \"a b\" \"a\"", "grid-template-areas: \"a b\" \"b a\"",
                            "grid-auto-flow: sideways"}) {
        CAPTURE(css);
        Fixture f(grid_page(std::string("#g { display: grid; width: 300px; ") + css + "; } .c { height: 20px; }",
                            {{"a", ""}, {"b", ""}}));
        f.frame();
        f.draw();
        CHECK_FALSE(f.log.empty());
    }
    for (const std::string& page :
         {grid_page("#g { display: grid; width: 0; grid-template-columns: repeat(999999, 0px); }",
                    {{"a", "grid-area: 99999 / -99999 / span 99999 / 99999"}, {"b", ""}, {"c", "grid-column: span 99999"}}),
          grid_page("#g { display: grid; grid-template-columns: repeat(auto-fit, 0px); }", {})}) {
        Fixture f(page);
        f.frame();
        f.draw();
    }
}

TEST_CASE("webui: CSS variables from :root, inherited, with a fallback and changed by a class") {
    Fixture f("<html><head><style>:root { --wide: 200px; --cols: var(--wide) 1fr; --edge: 1px solid var(--ink); --ink: red; } "
              "html > body { --tall: 40px; } .narrow { --wide: 60px; --cols: var(--wide) 1fr; } "
              "#g { position: absolute; left: 100px; top: 100px; width: 400px; display: grid; grid-template-columns: var(--cols); } "
              ".c { height: var(--tall); border: 0 solid var(--ink); background: var(--none, #123456); } "
              "</style></head><body><div id=\"g\" data-class-narrow=\"narrow\"><div class=\"c\" data-event-click=\"hit('a')\"></div>"
              "<div class=\"c\" data-event-click=\"hit('b')\"></div></div>"
              "<script>const ui = oe.state({ narrow: false }); "
              "function hit(id) { ui.narrow = true; oe.send('hit', { id }); }</script></body></html>");
    f.frame();
    CHECK(cell_at(f, 190, 38) == "a"); // and makes it narrow
    CHECK(cell_at(f, 190, 38) == "b");
    CHECK(cell_at(f, 50, 38) == "a");
    CHECK(cell_at(f, 50, 42) == "");
    CHECK_FALSE(f.draw().indices.empty()); // the fallback colour is drawn
    CHECK_MESSAGE(f.log.empty(), f.log);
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
