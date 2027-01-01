// The modern menus of oe-game (D-186), drawn with oe::ui::modern::Kit. What they do is MenuLogic.
#include "background.hpp"
#include "frontend.hpp"
#include "oe/codec/native/mod_info.hpp"
#include "oe/vfs/path.hpp"
#include "studio_page.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace oe::game {
namespace {

using ui::Face;
using ui::HAlign;
using ui::Icon;
using ui::Look;
using ui::Text;
using ui::UiRect;
using ui::VAlign;
namespace color = ui::color;

constexpr float kRow = 54;      // a line of settings
constexpr float kControl = 340; // width of its control

std::string grouped(std::int64_t value) {
    std::string s = std::to_string(value < 0 ? -value : value);
    for (int at = static_cast<int>(s.size()) - 3; at > 0; at -= 3) {
        s.insert(static_cast<std::size_t>(at), " ");
    }
    return value < 0 ? "-" + s : s;
}

// The game's texts hold "\n" as two characters.
std::string lines(std::string text) {
    for (std::size_t at = 0; (at = text.find(R"(\n)", at)) != std::string::npos; ++at) {
        text.replace(at, 2, 1, '\n');
    }
    return text;
}

// "mod:Maps/freeplay.e4m" as a player reads it: "Freeplay".
std::string map_title(const std::string& path) {
    std::string name = path.substr(path.find_last_of("/\\:") + 1);
    name = name.substr(0, name.rfind('.'));
    std::replace(name.begin(), name.end(), '_', ' ');
    if (!name.empty() && name[0] >= 'a' && name[0] <= 'z') {
        name[0] = static_cast<char>(name[0] - 'a' + 'A');
    }
    return name;
}

// Lines of a settings page: a name on the left, its control on the right.
class Rows {
  public:
    Rows(ui::Kit& kit, float x0, float x1, float top) : y(top), kit_(kit), x0_(x0), x1_(x1) {}
    float y;
    std::string help; // of the row under the pointer, else of the one the keyboard is on

    void section(std::string_view title) {
        y += 22;
        kit_.text({x0_, y, x1_, y + 34}, title, {.size = 26, .face = Face::Title});
        y += 40;
    }
    // A section of actions and their keys, with the names of the two columns.
    void key_section(std::string_view title) {
        section(title);
        constexpr const char* kColumns[] = {"Primary", "Secondary"};
        for (int i = 0; i < 2; ++i) {
            kit_.text(key_cell({x0_, y - 40, x1_, y - 6}, i), kColumns[i],
                      {.size = 17, .color = color::kInk2, .h = HAlign::Center});
        }
    }
    struct KeyAnswer {
        int change = -1, clear = -1; // the slot
    };
    // `waiting`: the slot whose new key is awaited, or -1.
    KeyAnswer keys(const model::KeyAction& action, const model::KeySlots& slots, int waiting) {
        KeyAnswer answer;
        const UiRect r = row(action.label, "", true);
        kit_.push_id(action.id);
        for (int i = 0; i < 2; ++i) {
            const UiRect cell = key_cell({r.x0, r.y0 + 7, r.x1, r.y0 + 47}, i);
            const auto h = kit_.hit(i == 0 ? "primary" : "secondary", cell);
            const model::InputKey key = slots[static_cast<std::size_t>(i)];
            const bool empty = key == model::kNoKey;
            kit_.fill(cell, waiting == i ? color::kSignal : h.over ? color::kRaise : color::kWell);
            kit_.text({cell.x0 + 8, cell.y0, cell.x1 - 8, cell.y1},
                      waiting == i ? "Press a key" : empty ? "–" : drivers::key_label(key),
                      {.size = 18,
                       .color = waiting == i ? color::kDark : empty ? color::kDim : color::kInk,
                       .face = Face::Strong,
                       .h = HAlign::Center});
            kit_.focus_ring(cell, h);
            const auto& typed = kit_.input().keys;
            if (h.clicked) {
                answer.change = i;
            } else if (h.right_clicked ||
                       (h.focused && (typed[ui::Input::Delete] || typed[ui::Input::Backspace]))) {
                answer.clear = i;
            }
        }
        kit_.pop_id();
        return answer;
    }
    bool toggle(const char* id, std::string_view label, bool& on, const char* tip = "", bool enabled = true) {
        const UiRect r = row(label, tip, enabled);
        return kit_.toggle(id, {x1_ - 54, r.y0 + 13, x1_, r.y0 + 41}, on, enabled);
    }
    bool choice(const char* id, std::string_view label, std::span<const char* const> names, int& picked,
                const char* tip = "", bool enabled = true) {
        const UiRect r = row(label, tip, enabled);
        if (names.size() > 4) {
            const auto at =
                static_cast<std::size_t>(std::clamp(picked, 0, static_cast<int>(names.size()) - 1));
            const int by = kit_.stepper(id, control(r), names[at], enabled);
            const int n = static_cast<int>(names.size());
            picked = by ? (static_cast<int>(at) + by + n) % n : picked;
            return by != 0;
        }
        float wide = 0;
        for (const char* name : names) {
            wide = std::max(wide, kit_.text_width(name, {.size = 18, .face = Face::Strong}));
        }
        wide = std::min((wide + 34) * static_cast<float>(names.size()) + 8,
                        std::max(kControl, (x1_ - x0_) * 0.66f));
        return kit_.segmented(id, {x1_ - wide, r.y0 + 7, x1_, r.y0 + 47}, names, picked, enabled);
    }
    int stepper(const char* id, std::string_view label, std::string_view value, const char* tip = "",
                bool enabled = true) {
        return kit_.stepper(id, control(row(label, tip, enabled)), value, enabled);
    }
    bool slider(const char* id, std::string_view label, float& value, float lo, float hi, const char* format,
                float step = 0, const char* tip = "", bool enabled = true) {
        const UiRect r = row(label, tip, enabled);
        char shown[32]{};
        std::snprintf(shown, sizeof shown, format, static_cast<double>(value));
        kit_.text({x1_ - 74, r.y0, x1_, r.y1}, shown,
                  {.size = 19, .color = enabled ? color::kInk : color::kDim, .h = HAlign::Right});
        return kit_.slider(id, {x1_ - kControl, r.y0 + 10, x1_ - 84, r.y0 + 44}, value, lo, hi, step,
                           enabled);
    }
    bool field(const char* id, std::string_view label, std::string& value, std::string_view hint,
               std::size_t most, bool secret = false, const char* tip = "", bool enabled = true) {
        return kit_.field(id, control(row(label, tip, enabled)), value, hint, most, secret, enabled);
    }
    void value(std::string_view label, std::string_view text) {
        const UiRect r = row(label, "", true);
        kit_.text({x1_ - 500, r.y0, x1_, r.y1}, text, {.size = 20, .face = Face::Strong, .h = HAlign::Right});
    }
    UiRect row(std::string_view label, const char* tip, bool enabled) {
        const UiRect r{x0_, y, x1_, y + kRow};
        kit_.text({x0_, y, x1_ - 60, y + kRow}, label,
                  {.size = 20, .color = enabled ? color::kInk : color::kDim});
        kit_.fill({x0_, y + kRow - 1, x1_, y + kRow}, ui::rgb(0xffffff, 30), 0);
        if (tip && *tip) {
            const bool over = r.contains(kit_.mouse_x(), kit_.mouse_y());
            if (over || (help.empty() && kit_.focus_within(r))) {
                help = tip;
            }
        }
        y += kRow;
        return r;
    }

  private:
    UiRect key_cell(const UiRect& r, int slot) const {
        constexpr float kGap = 10, kWide = (kControl - kGap) / 2;
        const float x = x1_ - kControl + static_cast<float>(slot) * (kWide + kGap);
        return {x, r.y0, x + kWide, r.y1};
    }
    UiRect control(const UiRect& r) const { return {x1_ - kControl, r.y0 + 7, x1_, r.y0 + 47}; }
    ui::Kit& kit_;
    float x0_, x1_;
};

struct GraphicsRows {
    Rows& rows;
    bool changed = false;
    const char* group = nullptr;

    std::string name(const render::GraphicsField& f) {
        if (!group || std::strcmp(group, f.group) != 0) {
            group = f.group;
            rows.section(render::graphics_group_title(f.group));
        }
        return std::string(f.group) + "." + f.key;
    }
    template <class T> void flag(const render::GraphicsField& f, T& value) {
        const std::string id = name(f);
        bool on = static_cast<bool>(value);
        if (rows.toggle(id.c_str(), f.label, on, f.help)) {
            value = static_cast<T>(on);
            changed = true;
        }
    }
    template <class T> void real(const render::GraphicsField& f, T& value, float lo, float hi) {
        const std::string id = name(f);
        auto x = static_cast<float>(value);
        if (rows.slider(id.c_str(), f.label, x, lo, hi, "%.2f", 0.01f, f.help)) {
            value = static_cast<T>(x);
            changed = true;
        }
    }
    template <class T> void whole(const render::GraphicsField& f, T& value, unsigned lo, unsigned hi) {
        const std::string id = name(f);
        auto x = static_cast<float>(value);
        if (rows.slider(id.c_str(), f.label, x, static_cast<float>(lo), static_cast<float>(hi), "%.0f", 1,
                        f.help)) {
            value = static_cast<T>(std::lround(x));
            changed = true;
        }
    }
    template <class T>
    void one_of(const render::GraphicsField& f, T& value, std::span<const std::uint32_t> allowed) {
        const std::string id = name(f);
        std::size_t at = 0;
        for (std::size_t i = 0; i < allowed.size(); ++i) {
            at = allowed[i] == value ? i : at;
        }
        const int by = rows.stepper(id.c_str(), f.label, std::to_string(value), f.help);
        if (by && !allowed.empty()) {
            at = (at + allowed.size() + (by > 0 ? 1 : allowed.size() - 1)) % allowed.size();
            value = static_cast<T>(allowed[at]);
            changed = true;
        }
    }
    template <class E>
    void choice(const render::GraphicsField& f, E& value, std::span<const char* const> names) {
        const std::string id = name(f);
        std::vector<const char*> titles;
        for (const char* n : names) {
            titles.push_back(render::graphics_choice_title(n));
        }
        int picked = static_cast<int>(value);
        if (rows.choice(id.c_str(), f.label, titles, picked, f.help)) {
            value = static_cast<E>(picked);
            changed = true;
        }
    }
};

class ModernMenu : MenuLogic {
  public:
    explicit ModernMenu(Frontend& frontend)
        : MenuLogic(frontend.game, frontend.gpu()), ui_(frontend), kit_(frontend.kit), background_(game, gpu),
          backdrops_(game) {}
    void run();

  private:
    Frontend& ui_;
    ui::Kit& kit_;
    Background background_;
    Backdrops backdrops_;
    StudioPage studio_;
    bool playing_film_ = false;
    bool show_mission_ = true; // bring the picked mission into view
    bool show_map_ = true;     // and the map to host
    float faded_ = 0;          // the backdrop's way in
    std::string backdrop_;
    std::string map_filter_, target_; // what is typed as a code or an address
    double last_ = 0;

    float body() const { return 126; }
    void open(Page page);
    void leave();
    void backdrop(bool front);
    std::string movie() const;
    void paragraph(const char* id, const UiRect& r, const std::string& text, float size = 21);
    bool list_row(std::size_t i, const UiRect& r, bool picked, bool enabled = true);
    void mod_icon(std::size_t i, const UiRect& r);
    std::string name_of(const std::string& path) const; // a map as players know it
    void setup();
    void title();
    void freeplay();
    void campaign();
    void briefing();
    void plan();
    void result();
    void mods();
    bool use_mod(std::size_t i); // mounts it
    void studio();
    void settings();
    void mod_rows(Rows& rows);
    void interface_rows(Rows& rows);
    void key_rows(Rows& rows);
    void show_tab(int to); // and the keyboard on its name
    std::optional<model::ControlMap> key_map_; // of the mounted game, while the settings are open
    struct KeyWait {
        model::Control control;
        int slot;
    };
    std::optional<KeyWait> key_wait_;
    std::string key_note_; // who lost the key just given
    void ask_interface();
    void network();
    void host();
    void maps(const UiRect& r);
    void credits();
    void film();
    void page();
};

// The mod's own video behind the menus, if it has one.
std::string ModernMenu::movie() const {
    if (game.page == Page::Setup || game.active >= game.mods.size()) {
        return {};
    }
    const std::string& file = game.mods[game.active].info.menu.background;
    return codec::native::is_video(file) && game.files.exists(file) ? file : std::string();
}

// The scene behind everything: the mod's own picture or video, else the first view of its map at night.
void ModernMenu::backdrop(bool front) {
    kit_.fill(kit_.screen(), color::kFront, 0);
    const double now = ui_.now();
    const auto dt = static_cast<float>(std::min(0.1, now - last_));
    last_ = now;
    if (game.page == Page::Setup) {
        return;
    }
    const auto& menu = game.mods[game.active].info.menu;
    std::string picture = game.screenshot.empty() && !background_.movie_failed() ? movie() : std::string();
    const bool video = !picture.empty();
    if (!video) {
        if (!menu.background.empty() && ui_.assets.image(menu.background)) {
            picture = menu.background;
        } else {
            const std::string first = game.freeplay.empty() ? std::string() : game.freeplay.front();
            picture = backdrops_.get(codec::native::map_file(game.files, menu.map).empty() ? first : menu.map,
                                     Backdrops::View::Night);
        }
    }
    if (picture != backdrop_) {
        backdrop_ = picture;
        faded_ = 0;
    }
    if (!backdrop_.empty() && (!video || background_.shows_movie())) {
        faded_ = game.screenshot.empty() ? std::min(1.0f, faded_ + dt * 1.6f) : 1;
        const float shown = faded_ * (front ? 0.34f : 1.0f);
        const auto tint = ui::rgb(0xffffff, static_cast<int>(shown * 255));
        if (video) {
            oe::ui::UiImage frame;
            frame.texture = background_.texture();
            frame.width = static_cast<int>(background_.width());
            frame.height = static_cast<int>(background_.height());
            kit_.picture(kit_.screen(), frame, true, tint);
        } else {
            kit_.picture(kit_.screen(), backdrop_, true, tint);
        }
    }
    if (!front) {
        kit_.gradient({0, 0, 860, kit_.height()}, ui::rgb(0x14191c, 225), ui::rgb(0x14191c, 0));
    }
}

void ModernMenu::open(Page page) {
    game.page = page;
    game.message.clear();
    switch (page) {
    case Page::Settings:
        draft = game.prefs;
        key_map_.reset();
        key_note_.clear();
        show_tab(tab);
        break;
    case Page::Network:
        join_mode = Joining::Lan;
        password.clear();
        pin.clear();
        target_.clear();
        default_network_map();
        refresh();
        request_online({"list"});
        game.message.clear(); // no internet helper: the local network still works
        break;
    case Page::Host:
        pending.reset();
        password.clear();
        show_map_ = true;
        break;
    case Page::Mods:
        chosen = game.active;
        break;
    case Page::Bug:
        ui_.bug.open(ui_, {});
        break;
    case Page::Studio:
        studio_.refresh();
        break;
    default:
        break;
    }
}

void ModernMenu::leave() {
    if (deployment) {
        deployment.reset();
    } else if (!installing.valid()) {
        const Page was = game.page;
        shader_trust.reset();
        previous();
        if (was == Page::Host && game.page == Page::Network) {
            open(Page::Network);
        }
    }
}

void ModernMenu::paragraph(const char* id, const UiRect& r, const std::string& text, float size) {
    const float dy = kit_.begin_scroll(id, r);
    const float h = kit_.text({r.x0, r.y0 + dy, r.x1 - 16, r.y0 + dy + 1e5f}, text,
                              {.size = size, .v = VAlign::Top, .wrap = true});
    kit_.end_scroll(r.y0 + h);
}

bool ModernMenu::list_row(std::size_t i, const UiRect& r, bool picked, bool enabled) {
    const auto h = kit_.hit("row" + std::to_string(i), r, enabled);
    kit_.fill(r, picked ? color::kSignal : h.over ? color::kRaise2 : color::kPanel);
    if (h.focused) {
        kit_.frame(r, color::kInk, 2);
    }
    return h.clicked;
}

void ModernMenu::mod_icon(std::size_t i, const UiRect& r) {
    if (!game.mods[i].icon.empty() && kit_.picture(r, "icon#" + std::to_string(i))) {
        return;
    }
    if (!kit_.picture(r, i ? "base:UI/Game/MainMenu/mm_icon_moddefault.dds"
                           : "base:UI/Game/MainMenu/mm_icon_modoriginal.dds")) {
        kit_.fill(r, color::kRaise);
    }
}

std::string ModernMenu::name_of(const std::string& path) const {
    for (const auto& m : game.missions) {
        if (vfs::fold_case(m.map.substr(m.map.find(':') + 1)) ==
            vfs::fold_case(path.substr(path.find(':') + 1))) {
            return map_title(path) + ", " + game.strings.text(m.name);
        }
    }
    return map_title(path);
}

void ModernMenu::setup() {
    const float x = 96;
    kit_.text({x, 150, x + 900, 260}, "OpenEmery", {.size = 92, .face = Face::Title});
    kit_.text({x, 290, x + 720, 360},
              "Choose the folder of your Emergency 4 or 911: First Responders installation.",
              {.size = 22, .color = color::kInk2, .v = VAlign::Top, .wrap = true});
    const bool entered = kit_.field("folder", {x, 384, x + 720, 434}, folder_path, "Folder", 1024);
    const UiRect row{x, 456, x + 720, 506};
    if (kit_.button("Open", Frontend::row_button(row, 0, 3), Look::Main, !folder_path.empty()) || entered) {
        game.discover(path_of(folder_path));
        if (game.page == Page::Home) {
            game.save_preferences();
        }
    }
    if (kit_.button("Browse", Frontend::row_button(row, 1, 3))) {
        gpu.choose_folder(folder_path);
    }
    if (kit_.button("Quit", Frontend::row_button(row, 2, 3))) {
        game.quit = true;
    }
    kit_.text({x, 530, x + 900, 600}, game.message,
              {.size = 20, .color = color::kBad, .v = VAlign::Top, .wrap = true});
}

void ModernMenu::title() {
    const float x = 96;
    kit_.text({x, 86, x + 900, 196}, "OpenEmery", {.size = 92, .face = Face::Title});
    constexpr std::pair<const char*, Page> kItems[] = {
        {"Free play", Page::Freeplay}, {"Campaign", Page::Campaign}, {"Multiplayer", Page::Network},
        {"Mods", Page::Mods},         {"Settings", Page::Settings},
        {"Studio", Page::Studio}, {"Quit", Page::Quit}};
    float y = 286;
    for (const auto& [name, to] : kItems) {
        if (ui_.menu_line(name, x, y)) {
            if (to == Page::Quit) {
                game.message.clear();
            }
            open(to);
        }
        y += 58;
    }
    // The game that is on, and the way to another one.
    const auto& mod = game.mods[game.active];
    const UiRect at{x, kit_.height() - 104, x + 520, kit_.height() - 44};
    const auto h = kit_.hit("change mod", at);
    float tx = at.x0;
    if (kit_.picture({at.x0, at.y0, at.x0 + 60, at.y1},
                     mod.icon.empty() ? "" : "icon#" + std::to_string(game.active))) {
        tx += 76;
    }
    kit_.text({tx, at.y0 + 4, at.x1, at.y0 + 32}, mod.info.name, {.size = 21, .face = Face::Strong});
    const Text small{.size = 18, .color = h.over || h.focused ? color::kSignal : color::kInk2};
    kit_.text({tx, at.y0 + 30, at.x1, at.y0 + 56}, "Change mod", small);
    kit_.fill({tx, at.y0 + 53, tx + kit_.text_width("Change mod", small), at.y0 + 54}, small.color, 0);
    if (h.clicked) {
        open(Page::Mods);
    }
    const auto link = [&](const char* name, float bottom, Page to) {
        const UiRect r{kit_.width() - 184, bottom - 30, kit_.width() - 64, bottom};
        const auto over = kit_.hit(name, r);
        kit_.text(r, name,
                  {.size = 18,
                   .color = over.over || over.focused ? color::kSignal : color::kInk2,
                   .h = HAlign::Right});
        if (over.clicked) {
            open(to);
        }
    };
    link("Report a bug", kit_.height() - 104, Page::Bug);
    link("Credits", kit_.height() - 74, Page::Credits);
    kit_.text({kit_.width() - 500, kit_.height() - 74, kit_.width() - 64, kit_.height() - 44},
              "Developer preview", {.size = 18, .color = color::kInk2, .h = HAlign::Right});
    if (!game.message.empty()) {
        const float w = 560;
        const float high = kit_.text_height(game.message, w - 40, {.size = 20, .wrap = true}) + 32;
        const UiRect r{kit_.width() - 64 - w, 64, kit_.width() - 64, 64 + high};
        kit_.fill(r, color::kPanel);
        kit_.fill({r.x0, r.y0, r.x0 + 4, r.y1}, color::kDanger, 0);
        kit_.text({r.x0 + 22, r.y0 + 16, r.x1 - 18, r.y1}, game.message,
                  {.size = 20, .v = VAlign::Top, .wrap = true});
    }
}

void ModernMenu::freeplay() {
    if (ui_.header("Free play")) {
        return leave();
    }
    const float x0 = ui_.left(), x1 = ui_.right(), split = x1 - 560;
    const UiRect view{x0, body(), split - 40, ui_.bottom()};
    kit_.fill(view, color::kPanel);
    const bool any = !game.freeplay.empty();
    if (any) {
        map = std::min(map, game.freeplay.size() - 1);
        const std::string top = backdrops_.get(game.freeplay[map], Backdrops::View::Top);
        if (!top.empty()) {
            kit_.push_clip(view);
            kit_.picture(view, top, true);
            kit_.gradient({view.x0, view.y1 - 150, view.x1, view.y1}, ui::rgb(0x0f1214, 0),
                          ui::rgb(0x0f1214, 200), true);
            kit_.pop_clip();
        } else if (backdrops_.busy()) {
            kit_.text(view, "Drawing the map", {.size = 20, .color = color::kDim, .h = HAlign::Center});
        }
        kit_.text({view.x0 + 24, view.y1 - 66, view.x1 - 24, view.y1 - 16}, map_title(game.freeplay[map]),
                  {.size = 40, .face = Face::Title});
    } else {
        kit_.text(view, "This game has no free play map",
                  {.size = 20, .color = color::kInk2, .h = HAlign::Center});
    }
    Rows rows(kit_, split, x1, body());
    constexpr const char* kModes[] = {"Endless", "Challenge"};
    int mode = challenge ? 1 : 0;
    if (rows.choice("mode", "Mode", kModes, mode)) {
        challenge = mode == 1;
    }
    if (game.freeplay.size() > 1) {
        if (const int by = rows.stepper("map", "Map", map_title(game.freeplay[map]))) {
            map =
                (map + game.freeplay.size() + (by > 0 ? 1 : game.freeplay.size() - 1)) % game.freeplay.size();
        }
    }
    constexpr const char* kFire[] = {"Original", "Realistic"};
    int fire = game.prefs.original_fire ? 0 : 1;
    bool changed = rows.choice("fire", "Fire simulation", kFire, fire);
    game.prefs.original_fire = fire == 0;
    changed |= rows.toggle("traffic", "Civilian traffic", game.prefs.traffic);
    if (changed) {
        game.save_preferences();
    }
    kit_.text(
        {split, rows.y + 22, x1, ui_.bottom()},
        lines(game.strings.text(challenge ? "ID_FREEPLAY_CHALLENGE_DESC" : "ID_FREEPLAY_NEVERENDING_DESC")),
        {.size = 19, .color = color::kInk2, .v = VAlign::Top, .wrap = true});
    float x = x0;
    if (kit_.button("Start", ui_.footer_button(x, 170), Look::Main, any)) {
        std::vector<std::string> extra;
        if (challenge) {
            extra.emplace_back("--challenge");
        }
        game.loading_title = challenge ? "Challenge" : "Free play";
        game.play(game.freeplay[map], extra);
    }
    ui_.message();
}

void ModernMenu::campaign() {
    if (ui_.header("Campaign")) {
        return leave();
    }
    const float x0 = ui_.left(), x1 = ui_.right();
    if (game.missions.empty()) {
        kit_.text({x0, body(), x1, body() + 60}, "This game has no campaign.",
                  {.size = 22, .color = color::kInk2});
        return;
    }
    mission = std::min(mission, game.missions.size() - 1);
    const UiRect list{x0, body(), x0 + 560, ui_.bottom()};
    if (std::exchange(show_mission_, false)) {
        const float at = list.y0 + static_cast<float>(mission) * 58;
        kit_.scroll_into_view("missions", at - 120, at + 180);
    }
    bool start = false;
    const float dy = kit_.begin_scroll("missions", list);
    float y = list.y0;
    for (std::size_t i = 0; i < game.missions.size(); ++i) {
        const auto& m = game.missions[i];
        const UiRect r{list.x0, y + dy, list.x1 - 16, y + dy + 54};
        if (list_row(i, r, i == mission)) {
            start = i == mission && kit_.input().double_click;
            mission = i;
        }
        const std::uint32_t ink = i == mission ? color::kDark : color::kInk;
        const std::uint32_t dim = i == mission ? color::kDark : color::kInk2;
        kit_.text({r.x0 + 18, r.y0, r.x0 + 60, r.y1}, std::to_string(m.index), {.size = 20, .color = dim});
        kit_.text({r.x0 + 64, r.y0, r.x1 - 100, r.y1}, game.strings.text(m.name),
                  {.size = 21, .color = ink, .face = Face::Strong});
        if (const auto score = game.best_scores.find(m.name);
            !game.active && score != game.best_scores.end()) {
            kit_.text({r.x1 - 90, r.y0, r.x1 - 18, r.y1}, std::to_string(score->second) + " %",
                      {.size = 20, .color = dim, .h = HAlign::Right});
        }
        y += 58;
    }
    kit_.end_scroll(y);

    const auto& m = game.missions[mission];
    const float px = list.x1 + 40;
    const UiRect view{px, body(), x1, std::max(body() + 200, ui_.bottom() - 150)};
    kit_.fill(view, color::kPanel);
    const std::string picture = backdrops_.get(m.map, Backdrops::View::Day);
    if (!picture.empty()) {
        kit_.picture(view, picture, true);
    }
    kit_.text({px, view.y1 + 18, x1, view.y1 + 76}, game.strings.text(m.name),
              {.size = 44, .face = Face::Title});
    std::string about = "Budget " + grouped(m.dispatch_budget());
    if (const auto score = game.best_scores.find(m.name); !game.active && score != game.best_scores.end()) {
        about += ", best result " + std::to_string(score->second) + " %";
    }
    kit_.text({px, view.y1 + 80, x1, view.y1 + 114}, about, {.size = 21, .color = color::kInk2});
    float x = x0;
    if (kit_.button("Briefing", ui_.footer_button(x, 190), Look::Main) || start) {
        game.page = Page::Briefing;
        playing_film_ = !m.briefing_video.empty();
    }
    ui_.message();
}

void ModernMenu::briefing() {
    const auto& m = game.missions[mission];
    if (ui_.header(game.strings.text(m.name))) {
        return leave();
    }
    const float x0 = ui_.left(), x1 = ui_.right(), split = x0 + 780;
    char id[16]; // the game's briefing texts: ID_01, ID_02, ...
    std::snprintf(id, sizeof id, "ID_%02d", m.index);
    const auto* text = game.strings.find(id);
    paragraph("briefing", {x0, body(), split, ui_.bottom()},
              text ? lines(*text) : "No briefing for this mission.");
    const UiRect view{split + 40, body(), x1,
                      std::min(ui_.bottom() - kRow - 20, body() + (x1 - split - 40) * 0.5625f)};
    kit_.fill(view, color::kPanel);
    const std::string picture = backdrops_.get(m.map, Backdrops::View::Day);
    if (!picture.empty()) {
        kit_.picture(view, picture, true);
    }
    Rows rows(kit_, split + 40, x1, view.y1 + 14);
    rows.value("Budget", grouped(m.dispatch_budget()));
    float x = x0;
    if (kit_.button(m.deployment_budget > 0 ? "Plan" : "Start", ui_.footer_button(x, 170), Look::Main)) {
        game.loading_title = game.strings.text(m.name);
        begin_mission();
        return;
    }
    if (!m.briefing_video.empty() && kit_.button("Replay film", ui_.footer_button(x, 170))) {
        playing_film_ = true;
    }
    ui_.message();
}

void ModernMenu::plan() {
    const auto& m = game.missions[mission];
    if (ui_.header("Deployment")) {
        return leave();
    }
    std::int64_t left = m.dispatch_budget();
    for (const auto& item : game.deployment) {
        left -= item.cost;
    }
    const auto title = [&](const std::string& unit) {
        const auto* name = game.strings.find("ID_NAME_" + unit);
        return name ? *name : unit;
    };
    const float x0 = ui_.left(), x1 = ui_.right(), split = x1 - 420;
    const UiRect list{x0, body(), split - 40, ui_.bottom()};
    const float dy = kit_.begin_scroll("plan", list);
    float y = list.y0;
    std::string crew_help;
    for (std::size_t i = 0; i < deployment_choices.size(); ++i) {
        const auto& u = *deployment_choices[i];
        const auto crew = deployment->default_crew(u);
        const auto price = deployment->deployment_cost(u, crew);
        const auto same = [&](const auto& item) { return item.unit == u.id && item.service == u.service; };
        const auto count = std::count_if(game.deployment.begin(), game.deployment.end(), same);
        const UiRect r{list.x0, y + dy, list.x1 - 16, y + dy + 60};
        kit_.push_id(i);
        kit_.fill(r, color::kPanel);
        kit_.text({r.x0 + 20, r.y0, r.x1 - 330, r.y1}, title(u.id), {.size = 21, .face = Face::Strong});
        kit_.text({r.x1 - 330, r.y0, r.x1 - 200, r.y1}, grouped(price),
                  {.size = 20, .color = price > left ? color::kDim : color::kInk2, .h = HAlign::Right});
        if (kit_.icon_button("Remove", {r.x1 - 160, r.y0 + 10, r.x1 - 120, r.y1 - 10}, Icon::Minus,
                             count > 0)) {
            game.deployment.erase(std::find_if(game.deployment.begin(), game.deployment.end(), same));
        }
        kit_.text({r.x1 - 120, r.y0, r.x1 - 60, r.y1}, std::to_string(count),
                  {.size = 24,
                   .color = count ? color::kSignal : color::kDim,
                   .face = Face::Strong,
                   .h = HAlign::Center});
        if (kit_.icon_button("Add", {r.x1 - 60, r.y0 + 10, r.x1 - 20, r.y1 - 10}, Icon::Plus,
                             price >= 0 && price <= left && game.deployment.size() < kMaxDeployment)) {
            game.deployment.push_back({u.id, u.service, static_cast<std::int32_t>(price)});
        }
        if (r.contains(kit_.mouse_x(), kit_.mouse_y()) && list.contains(kit_.mouse_x(), kit_.mouse_y())) {
            for (const auto& member : crew) {
                crew_help += (crew_help.empty() ? "" : "\n") + title(member);
            }
            if (crew.empty()) {
                crew_help = "No crew";
            }
        }
        kit_.pop_id();
        y += 64;
    }
    kit_.end_scroll(y);
    kit_.text({split, body(), x1, body() + 30}, "Budget left", {.size = 20, .color = color::kInk2});
    kit_.text({split, body() + 28, x1, body() + 90}, grouped(left), {.size = 54, .face = Face::Title});
    kit_.text({split, body() + 104, x1, body() + 190}, "You can call more vehicles during the mission.",
              {.size = 19, .color = color::kInk2, .v = VAlign::Top, .wrap = true});
    if (!crew_help.empty()) {
        kit_.text({split, body() + 210, x1, body() + 240}, "Crew", {.size = 26, .face = Face::Title});
        kit_.text({split, body() + 250, x1, ui_.bottom()}, crew_help,
                  {.size = 20, .v = VAlign::Top, .wrap = true});
    }
    float x = x0;
    if (kit_.button("Deploy", ui_.footer_button(x, 170), Look::Main)) {
        game.operation = mission;
        game.play(m.map);
    }
    ui_.message();
}

void ModernMenu::result() {
    const auto& m = game.missions[mission];
    const auto& status = game.report.status;
    const bool won = status.result == sim::MissionResult::Succeeded;
    const float x0 = 96, x1 = x0 + 860;
    kit_.text({x0, 70, x0 + 1200, 180}, won ? "Mission complete" : "Mission failed",
              {.size = 92, .face = Face::Title});
    kit_.text({x0, 178, x1, 214}, game.strings.text(m.name), {.size = 24, .color = color::kInk2});
    const UiRect list{x0, 246, x1, ui_.bottom()};
    const float dy = kit_.begin_scroll("result", list);
    Rows rows(kit_, x0, x1 - 16, list.y0 + dy);
    if (won) {
        rows.value("Efficiency",
                   std::to_string(std::lround(std::clamp(status.rating, 0.f, 1.f) * 100.f)) + " %");
    }
    rows.value("Money left", grouped(game.report.funds));
    for (const auto& text : {status.fail_reason, status.comment}) {
        if (!text.empty()) {
            rows.y += 16;
            rows.y += kit_.text({x0, rows.y, x1 - 16, rows.y + 1e4f}, lines(game.strings.text(text)),
                                {.size = 20, .v = VAlign::Top, .wrap = true});
        }
    }
    if (!game.report.objectives.empty()) {
        rows.section("Tasks");
    }
    for (const auto& goal : game.report.objectives) {
        const auto text = lines(game.strings.text(goal.key));
        const float h =
            std::max(40.0f, kit_.text_height(text, x1 - x0 - 70, {.size = 20, .wrap = true}) + 14);
        const Icon mark = goal.failed ? Icon::Cross : goal.accomplished ? Icon::Check : Icon::None;
        kit_.icon({x0, rows.y + 8, x0 + 24, rows.y + 32}, mark, goal.failed ? color::kBad : color::kGood);
        kit_.text({x0 + 40, rows.y + 7, x1 - 16, rows.y + h}, text,
                  {.size = 20,
                   .color = goal.failed || goal.accomplished ? color::kInk : color::kInk2,
                   .v = VAlign::Top,
                   .wrap = true});
        rows.y += h;
    }
    kit_.end_scroll(rows.y - dy);
    const bool next = won && !m.tutorial && !m.finale && mission + 1 < game.missions.size() &&
                      !game.missions[mission + 1].tutorial;
    float x = x0;
    if (next && kit_.button("Next mission", ui_.footer_button(x, 190), Look::Main)) {
        ++mission;
        game.page = Page::Briefing;
        playing_film_ = !game.missions[mission].briefing_video.empty();
        return;
    }
    if (kit_.button(won ? "Replay" : "Retry", ui_.footer_button(x, 150), next ? Look::Plain : Look::Main)) {
        game.page = Page::Briefing;
    }
    if (kit_.button("Missions", ui_.footer_button(x, 150)) || kit_.escape()) {
        leave();
    }
}

void ModernMenu::mods() {
    if (ui_.header("Mods")) {
        return leave();
    }
    const float x0 = ui_.left(), x1 = ui_.right();
    const UiRect list{x0, body(), x0 + 640, ui_.bottom()};
    bool activate = false;
    const float dy = kit_.begin_scroll("mods", list);
    float y = list.y0;
    for (std::size_t i = 0; i < game.mods.size(); ++i) {
        const auto& mod = game.mods[i];
        const UiRect r{list.x0, y + dy, list.x1 - 16, y + dy + 72};
        const bool picked = i == chosen;
        if (list_row(i, r, picked)) {
            install_note.clear();
            activate = picked && kit_.input().double_click;
            chosen = i;
        }
        const UiRect icon{r.x0 + 10, r.y0 + 10, r.x0 + 62, r.y0 + 62};
        mod_icon(i, icon);
        kit_.text({r.x0 + 80, r.y0, r.x1 - 90, r.y1}, mod.info.name,
                  {.size = 21, .color = picked ? color::kDark : color::kInk, .face = Face::Strong});
        if (i == game.active) {
            kit_.text({r.x1 - 90, r.y0, r.x1 - 18, r.y1}, "In use",
                      {.size = 18, .color = picked ? color::kDark : color::kInk2, .h = HAlign::Right});
        }
        y += 76;
    }
    kit_.end_scroll(y);

    chosen = std::min(chosen, game.mods.size() - 1);
    const auto& mod = game.mods[chosen];
    const float px = list.x1 + 48;
    mod_icon(chosen, {px, body(), px + 200, body() + 200});
    float ty = body() + 216;
    ty += kit_.text({px, ty, x1, ty + 400}, mod.info.name,
                    {.size = 44, .face = Face::Title, .v = VAlign::Top, .wrap = true}) +
          6;
    std::string by = mod.info.author;
    if (!mod.info.version.empty()) {
        by += (by.empty() ? "Version " : ", version ") + mod.info.version;
    }
    if (!by.empty()) {
        ty += kit_.text({px, ty, x1, ty + 200}, by,
                        {.size = 20, .color = color::kInk2, .v = VAlign::Top, .wrap = true}) +
              18;
    }
    if (!install_note.empty()) {
        ty += kit_.text({px, ty, x1, ty + 200}, install_note,
                        {.size = 20, .color = color::kSignal, .v = VAlign::Top, .wrap = true}) +
              18;
    }
    if (ty < ui_.bottom() - 40) {
        paragraph("about", {px, ty, x1, ui_.bottom()}, lines(mod.info.info), 20);
    }

    const bool idle = !installing.valid();
    float x = x0;
    const bool use = kit_.button("Use this mod", ui_.footer_button(x, 190), Look::Main, idle);
    if (kit_.button(idle ? "Install mod" : "Installing", ui_.footer_button(x, 170), Look::Plain, idle)) {
        gpu.choose_file({}, "Emergency 4 mod", "e4mod");
    }
    if (kit_.button("Add folder", ui_.footer_button(x, 160), Look::Plain, idle)) {
        gpu.choose_folder(utf8(game.base.parent_path()));
    }
    ui_.message();
    if ((use || activate) && idle) {
        use_mod(chosen);
    }
}

bool ModernMenu::use_mod(std::size_t i) {
    background_.stop_video(); // its worker reads the files that go
    if (!game.mount(i)) {
        return false;
    }
    ui_.assets.forget_pictures();
    mission = game.operation;
    map = 0;
    show_mission_ = true;
    return true;
}

void ModernMenu::studio() {
    const auto request = studio_.draw(ui_, [this](const std::string& path) { return name_of(path); });
    if (request.back) {
        studio_.release(ui_);
        return leave();
    }
    if (request.open) {
        open_studio_file(game, *request.open, [this](std::size_t i) { return use_mod(i); });
    }
}

void ModernMenu::mod_rows(Rows& rows) {
    auto& all = draft.mod;
    if (all.empty()) {
        kit_.text(rows.row("This game has no settings of its own.", "", true), "");
        return;
    }
    std::string mod;
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto& s = all[i];
        if (s.mod != mod) {
            rows.section(s.title);
            mod = s.mod;
        }
        const std::string id = "mod" + std::to_string(i);
        auto& v = s.value;
        const char* tip = s.tooltip.c_str();
        switch (s.type) {
        case model::ConfigType::Bool: {
            bool on = v.integer != 0;
            if (rows.toggle(id.c_str(), s.label, on, tip)) {
                v.integer = on ? 1 : 0;
            }
            break;
        }
        case model::ConfigType::Choice: {
            std::vector<const char*> names;
            for (const auto& c : s.choices) {
                names.push_back(c.c_str());
            }
            int picked = static_cast<int>(v.integer);
            if (!names.empty() && rows.choice(id.c_str(), s.label, names, picked, tip)) {
                v.integer = picked;
            }
            break;
        }
        case model::ConfigType::Int: {
            auto x = static_cast<float>(v.integer);
            if (rows.slider(id.c_str(), s.label, x, static_cast<float>(s.min_int),
                            static_cast<float>(s.max_int), "%.0f", 1, tip)) {
                v.integer = static_cast<std::remove_reference_t<decltype(v.integer)>>(std::lround(x));
            }
            break;
        }
        case model::ConfigType::Float: {
            auto x = static_cast<float>(v.number);
            if (rows.slider(id.c_str(), s.label, x, static_cast<float>(s.min_float),
                            static_cast<float>(s.max_float), "%.2f", 0, tip)) {
                v.number = x;
            }
            break;
        }
        case model::ConfigType::String:
            rows.field(id.c_str(), s.label, v.text, "", model::kMaxConfigText, false, tip);
            break;
        }
    }
}

void ModernMenu::interface_rows(Rows& rows) {
    auto& p = draft;
    rows.section("Interface");
    constexpr const char* kKinds[] = {"New", "Legacy"};
    int all = p.new_interface ? 0 : 1;
    if (rows.choice("new_interface", "In-game interface", kKinds, all)) {
        p.new_interface = all == 0;
    }
    if (const std::string key = game.mod_key(game.active); !key.empty()) {
        constexpr const char* kForMod[] = {"Automatic", "New", "Legacy"};
        const auto kept = p.mod_interface.find(key);
        int own = kept == p.mod_interface.end() ? 0 : kept->second ? 1 : 2;
        if (rows.choice("mod_interface", "For this mod", kForMod, own,
                        "Automatic: what the mod asks for, else the choice above.")) {
            if (own == 0) {
                p.mod_interface.erase(key);
            } else {
                p.mod_interface[key] = own == 1;
            }
        }
    }
    if (!game.uses_new_interface(p)) {
        return;
    }
    const auto pictures = [&](const char* id, const char* label, model::PictureSource& source) {
        constexpr const char* kSources[] = {"Automatic", "Rendered", "Original"};
        int picked = static_cast<int>(source);
        if (rows.choice(id, label, kSources, picked, "Automatic: what the mod asks for, else rendered.")) {
            source = static_cast<model::PictureSource>(picked);
        }
    };
    pictures("vehicle_pictures", "Vehicle pictures", p.vehicle_pictures);
    pictures("people_pictures", "People pictures", p.people_pictures);
    pictures("service_pictures", "Service buttons", p.service_pictures);
}

constexpr struct {
    const char* title;
    int tab;
} kSettingsPages[] = {{"Game", 0}, {"Controls", kControlsTab}, {"Graphics", 1},
                      {"Sound", 2}, {"Mods", 3},                {"Studio", 4}};

std::string tab_id(const char* title) {
    return std::string("tab ") + title; // the page's list has its title
}

void ModernMenu::show_tab(int to) {
    tab = to;
    for (const auto& page : kSettingsPages) {
        if (page.tab == tab) {
            kit_.focus(tab_id(page.title));
        }
    }
}

void ModernMenu::key_rows(Rows& rows) {
    if (!key_map_) {
        key_map_ = game.key_map();
    }
    auto& chosen = draft.keys;
    if (key_wait_) {
        const model::InputKey key = ui_.key_pressed;
        if (key != model::kNoKey || kit_.input().left_pressed || kit_.input().right_pressed) {
            if (key != model::kNoKey && key != model::InputKey::Escape) {
                const auto lost = model::choose_key(chosen, *key_map_, key_wait_->control,
                                                    static_cast<std::size_t>(key_wait_->slot), key);
                const auto* loser = model::find_key_action(lost);
                key_note_ = loser ? drivers::key_label(key) + " taken from " + loser->label + "." : "";
            }
            key_wait_.reset();
        }
    }
    const char* group = nullptr;
    for (const model::KeyAction& action : model::key_actions()) {
        if (!group || std::strcmp(group, action.group) != 0) {
            group = action.group;
            rows.key_section(group);
        }
        const int waiting = key_wait_ && key_wait_->control == action.control ? key_wait_->slot : -1;
        const auto answer = rows.keys(action, model::keys_of(*key_map_, chosen, action.control), waiting);
        if (answer.change >= 0) {
            key_wait_ = KeyWait{action.control, answer.change};
            key_note_.clear();
        } else if (answer.clear >= 0) {
            model::choose_key(chosen, *key_map_, action.control, static_cast<std::size_t>(answer.clear),
                              model::kNoKey);
            key_note_.clear();
        }
    }
    ui_.wait_for_key = key_wait_.has_value();
    rows.help = key_wait_            ? "Esc cancels."
                : !key_note_.empty() ? key_note_
                                     : "Enter or click sets a key. Delete or right click clears it.";
}

// Once for a mod with panels of its own: the answer is kept for that mod.
void ModernMenu::ask_interface() {
    const int answer = ui_.question("Interface of this mod",
                                    "This mod brings its own panels. The new interface does not show them.",
                                    "Switch to legacy UI", "Keep new UI");
    if (answer < 0) {
        return;
    }
    game.show_interface_question = false;
    if (const std::string key = game.mod_key(game.active); !key.empty()) {
        game.prefs.mod_interface[key] = answer == 0;
        game.save_preferences();
    }
}

void ModernMenu::settings() {
    if (ui_.header("Settings")) {
        return leave();
    }
    const float x0 = ui_.left(), px = x0 + 268;
    constexpr int kPageCount = static_cast<int>(std::size(kSettingsPages));
    int at_page = 0;
    for (int i = 0; i < kPageCount; ++i) {
        at_page = kSettingsPages[i].tab == tab ? i : at_page;
    }
    const auto& typed = kit_.input().keys;
    if (const int by = typed[ui::Input::PageDown] - typed[ui::Input::PageUp]; by != 0) {
        at_page = (at_page + by + kPageCount) % kPageCount;
        show_tab(kSettingsPages[at_page].tab);
    }
    for (int i = 0; i < kPageCount; ++i) {
        const auto& page = kSettingsPages[i];
        const float y = body() + static_cast<float>(i) * 48;
        const UiRect r{x0, y, x0 + 240, y + 44};
        const auto h = kit_.hit(tab_id(page.title), r);
        if (tab == page.tab || h.over || h.focused) {
            kit_.fill(r, tab == page.tab ? color::kSignal : color::kRaise);
        }
        kit_.text({r.x0 + 16, r.y0, r.x1, r.y1}, page.title,
                  {.size = 21, .color = tab == page.tab ? color::kDark : color::kInk, .face = Face::Strong});
        kit_.focus_ring(r, h);
        if (h.clicked) {
            tab = page.tab;
            at_page = i;
        }
    }
    const char* const list = kSettingsPages[at_page].title;
    auto& p = draft;
    const UiRect view{px, body(), px + 776, ui_.bottom()};
    if (game.show_interface_settings) { // the section is at the end of the first page
        kit_.scroll_to_end(list);
    }
    const float dy = kit_.begin_scroll(list, view);
    Rows rows(kit_, px, px + 760, body() + dy);
    switch (tab) {
    case 0: {
        rows.toggle("fullscreen", "Fullscreen", p.fullscreen);
        std::size_t size = 2;
        for (std::size_t i = 0; i < std::size(kSizes); ++i) {
            size = kSizes[i][0] == p.width && kSizes[i][1] == p.height ? i : size;
        }
        if (const int by =
                rows.stepper("size", "Window size",
                             std::to_string(p.width) + " × " + std::to_string(p.height), "", !p.fullscreen)) {
            size = (size + std::size(kSizes) + (by > 0 ? 1 : std::size(kSizes) - 1)) % std::size(kSizes);
            p.width = kSizes[size][0];
            p.height = kSizes[size][1];
        }
        rows.toggle("vsync", "Vertical sync", p.vsync);
        rows.toggle("hud", "Game interface", p.hud);
        rows.choice("edge_scroll", "Edge scrolling", kEdgeScroll, p.edge_scroll, kEdgeScrollHelp);
        rows.slider("scale", "Interface scale", p.scale, 0.5f, 2.0f, "%.2f", 0.05f);
        constexpr const char* kFire[] = {"Original", "Realistic"};
        int fire = p.original_fire ? 0 : 1;
        rows.choice("fire", "Fire simulation", kFire, fire,
                    "In multiplayer the host chooses the fire rules for everyone.");
        p.original_fire = fire == 0;
        rows.toggle("traffic", "Civilian traffic", p.traffic);
        rows.toggle(
            "unstuck", "Free stuck vehicles", p.unstuck_vehicles,
            "Your jammed vehicle drives through vehicles and people after 15 s. In multiplayer the host "
            "chooses for everyone.");
        constexpr const char* kLights[] = {"Lights only", "Full"};
        int lights = p.blue_lights_full_response ? 1 : 0;
        rows.choice(
            "blue", "Blue light response", kLights, lights,
            "Full: blue lights in older mods also make traffic yield and give priority at junctions. In "
            "multiplayer the host chooses for everyone.");
        p.blue_lights_full_response = lights == 1;
        constexpr const char* kWalk[] = {"Dynamic", "Always run"};
        int walk = p.squad_always_run ? 1 : 0;
        rows.choice("walk", "Walking speed", kWalk, walk,
                    "Dynamic: your people run only when alerted or hurt. In multiplayer the host chooses for "
                    "everyone.");
        p.squad_always_run = walk == 1;
        rows.field("player", "Player name", p.player, "Your name", 64);
        interface_rows(rows);
        break;
    }
    case 1: {
        constexpr const char* kTiers[] = {"Low", "Medium", "High", "Ultra"};
        // A changed detail makes the quality the player's own: no preset is on.
        int tier = p.graphics.is_custom() ? -1 : static_cast<int>(p.graphics.tier);
        if (rows.choice("tier", p.graphics.is_custom() ? "Quality (own)" : "Quality", kTiers, tier,
                        "Sets every option of this page.")) {
            p.graphics = p.graphics.with_tier(render::kGraphicsTiers[static_cast<std::size_t>(tier)]);
        }
        GraphicsRows visitor{rows};
        render::visit_graphics_fields(p.graphics, visitor);
        if (visitor.changed) {
            p.graphics.sanitize();
        }
        if (!shader_trust) {
            shader_trust =
                std::make_unique<drivers::ModShaderSession>(drivers::graphics_preferences_folder(), false);
            (void)shader_trust->load(game.files, false); // only lists the mods
        }
        if (!shader_trust->mods().empty()) {
            rows.section("Mod shaders");
        }
        for (const auto& mod : std::vector<std::string>(shader_trust->mods())) {
            bool trusted = shader_trust->trusted(mod);
            if (rows.toggle(
                    ("shader " + mod).c_str(), mod, trusted,
                    "Lets this mod run its own programs on your graphics card. Needs Allow mod shaders.")) {
                shader_trust->set_trusted(mod, trusted); // saved at once
            }
        }
        break;
    }
    case 2:
        rows.toggle("audio", "Sound", p.audio);
        rows.slider("master", "Volume", p.master, 0, 1, "%.2f", 0.01f, "", p.audio);
        for (std::size_t i = 0; i < p.volume.size(); ++i) {
            rows.slider(kBuses[i], kBuses[i], p.volume[i], 0, 1, "%.2f", 0.01f, "", p.audio);
        }
        rows.slider("doppler", "Doppler effect", p.doppler, 0, 2, "%.2f", 0.05f,
                    "How much a passing siren changes its pitch.", p.audio);
        break;
    case 3:
        mod_rows(rows);
        break;
    case kControlsTab:
        key_rows(rows);
        break;
    default: {
        rows.toggle("record", "Recording", p.record);
        constexpr std::size_t n = std::size(kRecordMinutes);
        std::size_t at = 0;
        for (std::size_t i = 0; i < n; ++i) {
            at = kRecordMinutes[i] <= p.record_minutes ? i : at;
        }
        if (const int by = rows.stepper("keep", "Keep", std::to_string(p.record_minutes) + " min", "",
                                        p.record)) {
            p.record_minutes = kRecordMinutes[(at + (by > 0 ? 1 : n - 1)) % n];
        }
        break;
    }
    }
    kit_.end_scroll(rows.y - dy);
    if (!rows.help.empty()) {
        kit_.text({px + 816, body() + 14, ui_.right(), ui_.bottom()}, rows.help,
                  {.size = 19, .color = color::kInk2, .v = VAlign::Top, .wrap = true});
    }
    float x = px;
    if (kit_.button("Done", ui_.footer_button(x, 150), Look::Main) && apply_settings()) {
        leave();
        return;
    }
    if (kit_.button("Reset page", ui_.footer_button(x, 160))) {
        reset_page();
        key_note_.clear();
    }
    ui_.message();
}

void ModernMenu::maps(const UiRect& r) {
    kit_.field("find map", {r.x0, r.y0, r.x1, r.y0 + 44}, map_filter_, "Find a map", 64);
    const auto wanted = vfs::fold_case(map_filter_);
    const UiRect list{r.x0, r.y0 + 52, r.x1, r.y1};
    if (std::exchange(show_map_, false) && map_filter_.empty()) {
        const float at = list.y0 + static_cast<float>(network_map) * 50;
        kit_.scroll_into_view("maps", at - 100, at + 150);
    }
    const float dy = kit_.begin_scroll("maps", list);
    float y = list.y0;
    for (std::size_t i = 0; i < game.maps.size(); ++i) {
        const std::string name = name_of(game.maps[i]);
        if (!wanted.empty() && vfs::fold_case(name).find(wanted) == std::string::npos) {
            continue;
        }
        const UiRect row{list.x0, y + dy, list.x1 - 16, y + dy + 46};
        const bool picked = i == network_map;
        if (list_row(i, row, picked)) {
            network_map = i;
        }
        kit_.text({row.x0 + 16, row.y0, row.x1 - 12, row.y1}, name,
                  {.size = 20, .color = picked ? color::kDark : color::kInk, .face = Face::Strong});
        y += 50;
    }
    kit_.end_scroll(y);
}

void ModernMenu::network() {
    if (ui_.header("Multiplayer")) {
        pending.reset();
        return leave();
    }
    poll_network();
    if (!game.launch.empty()) {
        return;
    }
    const bool busy = pending && !listing;
    const float x0 = ui_.left(), x1 = ui_.right();

    // A code or an address typed in goes before the picked game.
    const bool entered =
        kit_.field("code", {x1 - 452, 42, x1 - 132, 84}, target_, "Code or address", 200, false, !busy);
    const bool typed = !target_.empty();
    const bool is_code = target_.size() == 32 && target_.find_first_of(".:") == std::string::npos;
    const bool join_typed =
        kit_.button("Join", {x1 - 120, 42, x1, 84}, Look::Plain, typed && !busy) || (entered && typed);

    // Games on the local network and on the internet in one list.
    const float c1 = x0 + 20, c2 = x0 + (x1 - x0) * 0.42f, c3 = x1 - 290, c4 = x1 - 140;
    const Text head{.size = 17, .color = color::kInk2};
    kit_.text({c1, body(), c2, body() + 30}, "Game", head);
    kit_.text({c2, body(), c3, body() + 30}, "Map and mod", head);
    kit_.text({c3, body(), c4, body() + 30}, "Where", head);
    kit_.text({c4, body(), x1, body() + 30}, "Players", head);
    const float options = ui_.bottom() - 2 * kRow;
    const UiRect list{x0, body() + 34, x1, options - 20};
    const float dy = kit_.begin_scroll("games", list);
    float y = list.y0;
    std::size_t n = 0;
    bool start = false;
    const auto row = [&](const std::string& name, const std::string& what, const char* where,
                         const std::string& players, bool picked, bool enabled) {
        const UiRect r{list.x0, y + dy, list.x1 - 16, y + dy + 54};
        const bool clicked = list_row(n++, r, picked, enabled && !busy);
        const std::uint32_t ink = picked ? color::kDark : enabled ? color::kInk : color::kDim;
        const std::uint32_t dim = picked ? color::kDark : enabled ? color::kInk2 : color::kDim;
        kit_.text({c1, r.y0, c2 - 20, r.y1}, name, {.size = 21, .color = ink, .face = Face::Strong});
        kit_.text({c2, r.y0, c3 - 20, r.y1}, what, {.size = 19, .color = dim});
        kit_.text({c3, r.y0, c4 - 10, r.y1}, where, {.size = 19, .color = dim});
        kit_.text({c4, r.y0, r.x1 - 10, r.y1}, players, {.size = 19, .color = dim});
        y += 58;
        start |= clicked && picked && kit_.input().double_click;
        return clicked;
    };
    for (const auto& host : hosts) {
        const auto at = find_map(host.map);
        const bool fits = at != game.maps.size() && host.protocol == net::kProtocolVersion;
        const bool picked = join_mode == Joining::Lan && address == host.endpoint;
        if (row(host.endpoint, map_title(host.map), "LAN",
                fits                                     ? ""
                : host.protocol != net::kProtocolVersion ? "Other version"
                                                         : "No map",
                picked, fits)) {
            join_mode = Joining::Lan;
            address = host.endpoint;
            pin.clear();
            password.clear();
            selected_room.clear();
            network_map = at;
        }
    }
    bool locked = false;
    for (const auto& room : rooms) {
        const bool version = room.protocol == net::kProtocolVersion;
        const bool installed = find_map(room.map) != game.maps.size();
        const bool full = room.players >= 4;
        const bool picked = join_mode == Joining::Public && room.id == selected_room;
        locked |= picked && room.locked;
        if (row(room.name + (room.locked ? " (password)" : ""), map_title(room.map) + ", " + room.mods,
                "Internet",
                !version     ? "Other version"
                : !installed ? "No map"
                : full       ? "Full"
                             : std::to_string(room.players) + " of 4",
                picked, version && installed && !full)) {
            join_mode = Joining::Public;
            if (selected_room != room.id) {
                password.clear();
            }
            selected_room = room.id;
            address.clear();
        }
    }
    kit_.end_scroll(y);
    if (n == 0) {
        const bool looking = scan.valid() || (pending && listing);
        kit_.text({c1, list.y0, x1, list.y0 + 54},
                  looking ? "Looking for games" : "No games found. Host one, or join with a code.",
                  {.size = 20, .color = color::kInk2});
    }

    // Two columns of what joining needs.
    const float mid = (x0 + x1) * 0.5f;
    Rows a(kit_, x0, mid - 24, options), b(kit_, mid + 24, x1, options);
    a.field("name", "Your name", game.prefs.player, "Your name", 64, false, "", !busy);
    const bool to_address = typed ? !is_code : join_mode == Joining::Lan;
    if (to_address) {
        a.field("pin", "Host pin", pin, "Optional", 64, false, "", !busy);
    } else {
        a.field("password", "Password", password, locked ? "Needed" : "If needed", 128, true, "", !busy);
    }
    if (typed && to_address && !game.maps.empty()) {
        if (const int by = b.stepper("map", "Map", map_title(game.maps[network_map]), "", !busy)) {
            network_map =
                (network_map + game.maps.size() + (by > 0 ? 1 : game.maps.size() - 1)) % game.maps.size();
        }
    }
    if (!to_address) {
        b.toggle("relay", "Relay only (hides your address from players)", relay, "", !busy);
    }

    const bool ready = !pending || listing;
    const bool chosen_game = join_mode == Joining::Public ? !selected_room.empty() : !address.empty();
    const bool may = ready && !busy && !game.prefs.player.empty() && !game.maps.empty();
    float x = x0;
    const bool join = kit_.button(busy ? "Connecting" : "Join game", ui_.footer_button(x, 180), Look::Main,
                                  may && chosen_game);
    if (busy) {
        if (kit_.button("Cancel", ui_.footer_button(x, 130))) {
            pending.reset();
        }
    } else {
        if (kit_.button("Host a game", ui_.footer_button(x, 170))) {
            return open(Page::Host);
        }
        if (kit_.button("Refresh", ui_.footer_button(x, 130), Look::Plain, !scan.valid() && !pending)) {
            refresh();
            request_online({"list"});
        }
    }
    ui_.message();
    if (may && join_typed) {
        pending.reset();
        if (is_code) {
            join_mode = Joining::Code;
            code = target_;
        } else {
            join_mode = Joining::Direct;
            address = target_;
        }
        game.loading_title = "Multiplayer";
        submit_network();
    } else if (may && chosen_game && (join || start)) {
        pending.reset();
        game.loading_title = "Multiplayer";
        submit_network();
    }
}

void ModernMenu::host() {
    if (ui_.header("Host a game")) {
        pending.reset();
        return leave();
    }
    poll_network();
    if (!game.launch.empty() || game.maps.empty()) {
        return;
    }
    const bool busy = pending != nullptr;
    const float x0 = ui_.left(), x1 = ui_.right(), split = x1 - 520;
    Rows rows(kit_, x0, split - 48, body());
    constexpr const char* kWho[] = {"LAN", "Address", "Public", "With code"};
    constexpr const char* kWhat[] = {"Players on your network see the game in their list.",
                                     "Nobody sees the game. Players type your address.",
                                     "Everybody on the internet sees the game.",
                                     "Only players with your code can join over the internet."};
    int who = static_cast<int>(hosting_mode);
    if (rows.choice("who", "Who can join", kWho, who, "", !busy)) {
        hosting_mode = static_cast<Hosting>(who);
        password.clear();
        game.message.clear();
    }
    rows.y += 10 +
              kit_.text({x0, rows.y + 10, split - 48, rows.y + 70}, kWhat[who],
                        {.size = 18, .color = color::kInk2, .v = VAlign::Top, .wrap = true}) +
              10;
    const bool online = internet();
    constexpr const char* kModes[] = {"Endless", "Challenge"};
    int mode = challenge ? 1 : 0;
    if (rows.choice("mode", "Mode", kModes, mode, "", !busy)) {
        challenge = mode == 1;
    }
    rows.field("name", "Your name", game.prefs.player, "Your name", 64, false, "", !busy);
    if (online) {
        rows.field("server", "Game name", server_name, "Your name", 80, false, "", !busy);
        rows.field("password", "Password", password, "Optional", 128, true, "", !busy);
        rows.toggle("relay", "Relay only (hides your address from players)", relay, "", !busy);
    } else {
        rows.field("port", "Port", port, "42140", 5, false, "", !busy);
    }
    rows.field("bans", "Blocked addresses", bans, "Optional, with commas", 512, false, "", !busy);
    network_map = std::min(network_map, game.maps.size() - 1);
    kit_.block(busy);
    maps({split, body(), x1, ui_.bottom()});
    kit_.block(false);
    float x = x0;
    if (kit_.button(busy ? "Connecting" : "Create", ui_.footer_button(x, 170), Look::Main,
                    !busy && !game.prefs.player.empty())) {
        game.loading_title = "Multiplayer";
        submit_network();
    }
    if (busy && kit_.button("Cancel", ui_.footer_button(x, 130))) {
        pending.reset();
    }
    ui_.message();
}

void ModernMenu::credits() {
    if (ui_.header("Credits")) {
        return leave();
    }
    paragraph("credits", {ui_.left(), body(), ui_.right(), kit_.height() - 40},
              "OpenEmery contributors\n\n" + game.credits, 20);
}

void ModernMenu::film() {
    const bool over = background_.film(game.missions[mission].briefing_video, ui_.now());
    kit_.fill(kit_.screen(), ui::rgb(0), 0);
    if (background_.texture()) {
        const float w = background_.width(), h = background_.height();
        const float k = std::min(kit_.width() / w, kit_.height() / h);
        const float x = (kit_.width() - w * k) * 0.5f, y = (kit_.height() - h * k) * 0.5f;
        kit_.texture({x, y, x + w * k, y + h * k}, background_.texture());
    }
    const bool skip = kit_.button("Skip", {kit_.width() - 184, kit_.height() - 86, kit_.width() - 64,
                                           kit_.height() - 36}) ||
                      kit_.escape() || kit_.input().keys[ui::Input::Space];
    playing_film_ = !(over || skip);
}

void ModernMenu::page() {
    const bool front = game.page != Page::Home && game.page != Page::Quit && game.page != Page::Debriefing;
    backdrop(front);
    switch (game.page) {
    case Page::Setup:
        return setup();
    case Page::Home:
        if (game.asks_interface()) {
            kit_.block(true);
            title();
            kit_.block(false);
            return ask_interface();
        }
        title();
        if (game.page == Page::Home && kit_.escape()) {
            leave();
        }
        return;
    case Page::Quit: {
        kit_.block(true);
        title();
        kit_.block(false);
        const int answer = ui_.question("Quit OpenEmery?", "", "Quit", "Stay");
        if (answer == 1) {
            game.quit = true;
        } else if (answer == 0) {
            open(Page::Home);
        }
        return;
    }
    case Page::Mods:
        return mods();
    case Page::Campaign:
        return campaign();
    case Page::Briefing:
        return deployment ? plan() : briefing();
    case Page::Debriefing:
        return result();
    case Page::Freeplay:
        return freeplay();
    case Page::Credits:
        return credits();
    case Page::Bug:
        if (ui_.bug.draw(ui_)) {
            leave();
        }
        return;
    case Page::Settings:
        return settings();
    case Page::Studio:
        return studio();
    case Page::Host:
        return host();
    default:
        return network();
    }
}

void ModernMenu::run() {
    draft = game.prefs;
    tab = game.initial_tab;
    mission = game.operation;
    default_network_map();
    if (game.page == Page::Direct) {
        game.page = Page::Network;
    }
    if (game.page == Page::Network) {
        open(Page::Network);
    }
    if (game.page == Page::Mods) {
        chosen = game.active;
    }
    if (game.page == Page::Bug) {
        open(Page::Bug);
    }
    const bool picture = !game.screenshot.empty();
    int frames = 0;
    while (!game.quit && game.launch.empty()) {
        if (!ui_.begin()) {
            return;
        }
        if (auto folder = gpu.take_chosen_folder()) {
            take_folder(*folder);
        }
        finish_install();
        if (game.show_loading) {
            kit_.fill(kit_.screen(), ui::rgb(0x0f1214), 0);
            game.loading_title = "Free play";
            ui_.loading_page({"Building the city", {}, 0.4f});
        } else if (playing_film_ && !picture) {
            film();
        } else {
            if (!picture) {
                background_.update(ui_.now(), movie());
            }
            page();
        }
        backdrops_.update(ui_.now());
        if (picture) {
            // The second frame: the kit knows then what its lists hold. Pictures being made come first.
            const auto shot = ui_.capture();
            if (!shot) {
                std::fprintf(stderr, "%s\n", shot.error().message.c_str());
                return;
            }
            if (backdrops_.busy() || studio_.busy()) { // its picture is there two frames later
                frames = 0;
            } else if (++frames >= 2 && ui_.now() > 0.8) {
                if (const auto saved = ui_.save(*shot); !saved) {
                    std::fprintf(stderr, "%s\n", saved.error().message.c_str());
                    return;
                }
                game.quit = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        ui_.end();
        if (!game.launch.empty() &&
            ui_.begin()) { // what stays on screen until the session's renderer is there
            kit_.fill(kit_.screen(), ui::rgb(0x0f1214), 0);
            ui_.loading_page({"Starting", {}, 0.02f});
            ui_.end();
        }
    }
}

} // namespace

void modern_menu(Frontend& frontend) {
    ModernMenu(frontend).run();
}

} // namespace oe::game
