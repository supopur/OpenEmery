#include "frontend.hpp"

#include "oe/crash/send.hpp"

#include "engine_data.hpp"
#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/drivers/soft_window.hpp"
#include "oe/codec/image/truetype.hpp"
#include "oe/codec/native/mod_info.hpp"
#include "oe/drivers/map_picture.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>

namespace oe::game {
namespace {

using ui::Face;
using ui::HAlign;
using ui::Look;
using ui::Text;
using ui::UiRect;
using ui::VAlign;
namespace color = ui::color;

constexpr std::size_t kMaxFile = 64 * 1024 * 1024;

Bytes read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto size = in ? static_cast<std::int64_t>(in.tellg()) : 0;
    if (size <= 0 || size > static_cast<std::int64_t>(kMaxFile)) {
        return {};
    }
    Bytes data(static_cast<std::size_t>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return in ? data : Bytes{};
}

std::optional<model::Image> decode(const Bytes& data) {
    if (data.size() >= 4 && std::string_view(reinterpret_cast<const char*>(data.data()), 4) == "DDS ") {
        if (const auto texture = codec::image::read_dds(data)) {
            if (auto pixels = codec::image::decode_level(*texture, 2048)) {
                return std::move(*pixels);
            }
        }
        return std::nullopt;
    }
    auto picture = codec::image::read_image(data);
    return picture ? std::optional(std::move(*picture)) : std::nullopt;
}

} // namespace

// --- Assets

void FrontendAssets::bind(drivers::Renderer& renderer) {
    fonts_.clear();
    pictures_.clear();
    icons_ = 0;
    gpu_ = &renderer;
}

void FrontendAssets::release() {
    if (!gpu_) {
        return;
    }
    for (const auto& [key, font] : fonts_) {
        if (font.texture) {
            gpu_->destroy_texture(font.texture);
        }
    }
    if (icons_) {
        gpu_->destroy_texture(icons_);
    }
    forget_pictures();
    fonts_.clear();
    icons_ = 0;
    gpu_ = nullptr;
}

void FrontendAssets::forget_pictures() {
    for (const auto& [path, picture] : pictures_) {
        if (picture) {
            gpu_->destroy_texture(picture->texture);
        }
    }
    pictures_.clear();
}

void FrontendAssets::forget_picture(const std::string& path) {
    if (const auto it = pictures_.find(path); it != pictures_.end()) {
        if (it->second) {
            gpu_->destroy_texture(it->second->texture);
        }
        pictures_.erase(it);
    }
}

void FrontendAssets::put_picture(const std::string& name, const model::Image& pixels) {
    forget_picture(name);
    auto& slot = pictures_[name];
    if (const auto texture = gpu_->create_texture(pixels, false)) {
        slot = std::make_unique<oe::ui::UiImage>();
        slot->texture = *texture;
        slot->width = static_cast<int>(pixels.width);
        slot->height = static_cast<int>(pixels.height);
    }
}

const render::UiFont* FrontendAssets::font(Face face, int pixels) {
    const auto [it, fresh] = fonts_.try_emplace({face, pixels});
    if (!fresh) {
        return it->second.font.get();
    }
    static constexpr const char* kFiles[] = {"SofiaSansSemiCondensed-Regular.ttf",
                                             "SofiaSansSemiCondensed-SemiBold.ttf",
                                             "SofiaSansExtraCondensed-Bold.ttf"};
    static_assert(std::size(kFiles) == static_cast<std::size_t>(Face::Count));
    const auto index = static_cast<std::size_t>(face);
    if (faces_[index].empty()) {
        faces_[index] = read_file(viewer::engine_data_dir() / "OpenEmery/UI/Fonts" / kFiles[index]);
        if (faces_[index].empty()) {
            std::fprintf(stderr, "Menus: font %s is missing from the engine's data folder\n", kFiles[index]);
        }
    }
    // Sofia Sans: ascent 0.9, descent 0.3 and capitals 0.655 of the em.
    const auto em = static_cast<float>(pixels);
    codec::image::TrueTypeCells cells;
    cells.height = static_cast<std::uint32_t>(std::ceil(em * 1.2f));
    cells.baseline = std::round(em * 0.9f);
    cells.cap_height = em * 0.655f;
    cells.padding = 2;
    auto baked = codec::image::read_truetype(faces_[index], cells);
    if (!baked || !baked->atlas) {
        return nullptr;
    }
    const auto width = baked->atlas->width, height = baked->atlas->height;
    const auto texture = gpu_->create_texture(*baked->atlas, false);
    if (!texture) {
        return nullptr;
    }
    baked->atlas.reset();
    it->second.texture = *texture;
    it->second.font = std::make_unique<render::UiFont>(std::move(*baked), *texture, width, height);
    return it->second.font.get();
}

std::uint32_t FrontendAssets::icons() {
    if (!icons_) {
        if (icon_file_.empty()) {
            icon_file_ = read_file(viewer::engine_data_dir() / "OpenEmery/UI/icons.png");
        }
        if (const auto atlas = icon_file_.empty() ? std::nullopt : decode(icon_file_)) {
            if (const auto texture = gpu_->create_texture(*atlas, false)) {
                icons_ = *texture;
            }
        }
    }
    return icons_;
}

const oe::ui::UiImage* FrontendAssets::image(const std::string& path) {
    const auto [it, fresh] = pictures_.try_emplace(path);
    if (!fresh) {
        return it->second.get();
    }
    Bytes data;
    if (path.starts_with("file:")) {
        data = read_file(path_of(path.substr(5)));
    } else if (path.starts_with("icon#")) {
        const auto i = static_cast<std::size_t>(std::atoi(path.c_str() + 5));
        if (i < game_.mods.size()) {
            data = game_.mods[i].icon;
        }
    } else if (auto read = game_.files.read(path)) {
        data = std::move(*read);
    }
    const auto pixels = data.empty() ? std::nullopt : decode(data);
    if (!pixels) {
        return nullptr;
    }
    const auto texture = gpu_->create_texture(*pixels, false);
    if (!texture) {
        return nullptr;
    }
    auto picture = std::make_unique<oe::ui::UiImage>();
    picture->texture = *texture;
    picture->width = static_cast<int>(pixels->width);
    picture->height = static_cast<int>(pixels->height);
    return (it->second = std::move(picture)).get();
}

// --- Frontend

void Frontend::bind(drivers::Renderer& renderer) {
    gpu_ = &renderer;
    assets.bind(renderer);
    renderer.set_debug_ui_visible(false);
    left_was_ = right_was_ = false;
}

void Frontend::release() {
    if (gpu_) {
        gpu_->set_text_input(false);
        assets.release();
        gpu_ = nullptr;
    }
}

double Frontend::now() const {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

bool Frontend::begin() {
    drivers::InputFrame in;
    gpu_->poll_input(in);
    if (in.quit) {
        game.quit = true;
        return false;
    }
    read(in);
    if (game.screenshot.empty()) {
        gpu_->drawable_size(width_, height_);
    } else {
        width_ = static_cast<std::uint32_t>(game.prefs.width);
        height_ = static_cast<std::uint32_t>(game.prefs.height);
        input_ = {};
    }
    width_ = std::max(1u, width_);
    height_ = std::max(1u, height_);
    kit.begin(assets, input_, static_cast<float>(width_), static_cast<float>(height_), now());
    return true;
}

void Frontend::begin(const drivers::InputFrame& in, std::uint32_t width, std::uint32_t height) {
    read(in);
    width_ = std::max(1u, width);
    height_ = std::max(1u, height);
    kit.begin(assets, input_, static_cast<float>(width_), static_cast<float>(height_), now());
}

void Frontend::read(const drivers::InputFrame& in) {
    using drivers::Key;
    const auto typed = [&](Key k) { return in.struck[static_cast<std::size_t>(k)]; };
    const bool command = in.is_held(Key::Cmd) || in.is_held(Key::Ctrl);
    input_ = {};
    input_.mouse_x = in.mouse_x;
    input_.mouse_y = in.mouse_y;
    input_.wheel = in.wheel;
    input_.double_click = in.left_double_clicked;
    input_.left_down = in.left_button;
    input_.right_down = in.right_button;
    input_.left_pressed = in.left_pressed;
    input_.right_pressed = in.right_pressed;
    // A quick click can go down and up between two frames.
    input_.left_released = !in.left_button && (left_was_ || in.left_pressed);
    input_.right_released = !in.right_button && (right_was_ || in.right_pressed);
    left_was_ = in.left_button;
    right_was_ = in.right_button;
    key_pressed = model::kNoKey;
    if (wait_for_key) {
        for (std::size_t k = 0; k < std::size(in.pressed); ++k) {
            const auto key = static_cast<Key>(k);
            if (in.pressed[k] && (key == Key::Escape || model::key_can_be_chosen(key))) {
                key_pressed = key;
                break;
            }
        }
        return;
    }
    using In = ui::Input;
    const bool shift = in.is_held(Key::Shift);
    input_.keys[In::Next] = typed(Key::Tab) && !shift;
    input_.keys[In::Previous] = typed(Key::Tab) && shift;
    constexpr std::pair<In::Key, Key> kKeys[] = {
        {In::Up, Key::Up},         {In::Down, Key::Down},   {In::Left, Key::Left},
        {In::Right, Key::Right},   {In::Space, Key::Space}, {In::Backspace, Key::Backspace},
        {In::Delete, Key::Delete}, {In::Home, Key::Home},   {In::End, Key::End},
        {In::PageUp, Key::PageUp}, {In::PageDown, Key::PageDown}};
    for (const auto& [to, from] : kKeys) {
        input_.keys[to] = typed(from);
    }
    input_.keys[In::Enter] = in.was_pressed(Key::Enter) || in.was_pressed(Key::KeypadEnter);
    input_.keys[In::Escape] = in.was_pressed(Key::Escape);
    if (command) {
        input_.keys[In::SelectAll] = typed(Key::A);
        input_.keys[In::Copy] = typed(Key::C);
        input_.keys[In::Cut] = typed(Key::X);
        input_.keys[In::Paste] = typed(Key::V);
        if (input_.keys[In::Paste] && gpu_) {
            input_.clipboard = gpu_->clipboard();
        }
    } else {
        for (const auto& event : in.typed) {
            if (event.kind == model::TextInputEvent::Kind::Text) {
                input_.text += event.text;
            }
        }
    }
}

void Frontend::end(const render::FrameParams& scene, const render::DrawList& list,
                   const render::ShadowFrame* shadows) {
    kit.end();
    if (!kit.copied().empty()) {
        gpu_->set_clipboard(kit.copied());
    }
    gpu_->set_text_input(kit.typing());
    render::FrameParams frame = scene;
    frame.ui = &kit.list();
    if (auto drawn = gpu_->draw(frame, list, shadows); !drawn) {
        std::fprintf(stderr, "Menus: %s\n", drawn.error().message.c_str());
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}

Result<model::Image> Frontend::capture(const render::FrameParams& scene, const render::DrawList& list,
                                       const render::ShadowFrame* shadows) {
    kit.end();
    render::FrameParams frame = scene;
    frame.ui = &kit.list();
    return gpu_->draw_to_image(frame, list, width_, height_, shadows);
}

Result<void> Frontend::save(const model::Image& picture) const {
    const auto png = codec::image::write_png(picture);
    if (!png) {
        return make_error(png.error().message);
    }
    std::ofstream out(path_of(game.screenshot), std::ios::binary);
    out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
    if (!out.good()) {
        return make_error("cannot write " + game.screenshot);
    }
    return {};
}

// Very wide windows keep the page's lines readable: it stays in the middle.
float Frontend::left() const {
    return std::max(64.0f, (kit.width() - 1900) * 0.5f);
}
float Frontend::right() const {
    return kit.width() - left();
}

bool Frontend::header(std::string_view title) {
    const float x = left();
    const bool back = kit.icon_button("Back", {x, 40, x + 44, 84}, ui::Icon::Back);
    kit.text({x + 68, 34, right(), 90}, title, {.size = 54, .face = Face::Title});
    return back || (!kit.typing() && kit.escape());
}

UiRect Frontend::footer_button(float& x, float width) const {
    const UiRect r{x, kit.height() - 86, x + width, kit.height() - 36};
    x += width + 12;
    return r;
}

UiRect Frontend::row_button(const UiRect& row, int i, int n) {
    constexpr float kGap = 12;
    const float w = (row.x1 - row.x0 - kGap * static_cast<float>(n - 1)) / static_cast<float>(n);
    const float x = row.x0 + (w + kGap) * static_cast<float>(i);
    return {x, row.y0, x + w, row.y1};
}

bool Frontend::menu_line(const char* name, float x, float y) {
    const float wide = kit.text_width(name, {.size = 46, .face = Face::Title});
    const UiRect r{x - 16, y, x + wide + 18, y + 54};
    const auto h = kit.hit(name, r);
    const bool on = h.over || h.focused;
    if (on) {
        kit.fill(r, color::kSignal, 2);
    }
    kit.text({x, y, x + wide + 60, y + 54}, name,
             {.size = 46, .color = on ? color::kDark : color::kInk, .face = Face::Title});
    return h.clicked;
}

void Frontend::message() {
    if (!game.message.empty()) {
        const float y = kit.height() - 86;
        kit.text({kit.width() * 0.5f, y, right(), y + 50}, game.message,
                 {.size = 19, .color = color::kBad, .h = HAlign::Right, .wrap = true});
    }
}

int Frontend::question(std::string_view title, std::string_view text, const char* yes, const char* no) {
    kit.fill(kit.screen(), ui::rgb(0x0b0e10, 190), 0);
    const float w = 620, inner = w - 72;
    const float words = text.empty() ? 0 : kit.text_height(text, inner, {.size = 20, .wrap = true}) + 24;
    const float h = 190 + words;
    const float x = (kit.width() - w) * 0.5f, y = (kit.height() - h) * 0.5f;
    kit.fill({x, y, x + w, y + h}, color::kPanel);
    kit.text({x + 36, y + 28, x + w - 36, y + 78}, title, {.size = 40, .face = Face::Title});
    kit.text({x + 36, y + 92, x + w - 36, y + 92 + words}, text,
             {.size = 20, .color = color::kInk2, .v = VAlign::Top, .wrap = true});
    const UiRect row{x + 36, y + h - 86, x + w - 36, y + h - 36};
    const bool sure = kit.button(yes, row_button(row, 0, 2), Look::Main);
    const bool not_so = kit.button(no, row_button(row, 1, 2)) || kit.escape();
    return sure ? 1 : not_so ? 0 : -1;
}

void Frontend::loading_page(const viewer::SetupProgress& progress) {
    const float w = kit.width(), h = kit.height();
    kit.gradient({0, h - 330, w, h}, ui::rgb(0x0f1214, 0), ui::rgb(0x0f1214, 235), true);
    kit.text({64, h - 154, w * 0.7f, h - 86}, game.loading_title, {.size = 64, .face = Face::Title});
    const std::string sub = !progress.detail.empty()         ? progress.detail
                            : game.active < game.mods.size() ? game.mods[game.active].info.name
                                                             : std::string();
    kit.text({64, h - 82, w * 0.7f, h - 46}, sub, {.size = 21, .color = color::kInk2});
    kit.text({w * 0.7f, h - 82, w - 64, h - 46}, progress.status,
             {.size = 21, .color = color::kInk2, .h = HAlign::Right});
    kit.fill({0, h - 7, w, h}, color::kWell, 0);
    if (progress.fraction >= 0) {
        shown_ = std::max(shown_, std::min(1.0f, progress.fraction));
        kit.fill({0, h - 7, w * shown_, h}, color::kSignal, 0);
    } else { // nobody knows how long
        const float at = static_cast<float>(std::fmod(now() * 0.45, 1.3)) - 0.3f;
        kit.fill({w * std::max(0.0f, at), h - 7, w * std::min(1.0f, at + 0.3f), h}, color::kSignal, 0);
    }
}

// --- Backdrops

std::string Backdrops::get(const std::string& map, View view) {
    if (map.empty() || map == "flat") {
        return {};
    }
    if (auto shipped = codec::native::map_picture_path({map, view}); game_.files.exists(shipped)) {
        return shipped;
    }
    if (game_.program.empty()) {
        return {};
    }
    const std::string key = vfs::fold_case(map) + "#" + std::to_string(static_cast<int>(view)) + "#" +
                            std::to_string(game_.active);
    auto it = files_.find(key);
    if (it == files_.end()) {
        // Named by what is in the map, so that an edited map gets a new picture.
        std::string file;
        const auto folder = drivers::preferences_folder("oe-game");
        if (const auto data = game_.files.read(map); data && folder) {
            std::uint64_t hash = 14695981039346656037u + 2; // + the pictures' own version, see update()
            const auto add = [&](std::uint8_t byte) { hash = (hash ^ byte) * 1099511628211u; };
            for (const std::uint8_t byte : *data) {
                add(byte);
            }
            for (const char c : utf8(game_.mods[game_.active].path)) {
                add(static_cast<std::uint8_t>(c));
            }
            char name[40];
            std::snprintf(name, sizeof name, "%016llx-%d.png", static_cast<unsigned long long>(hash),
                          static_cast<int>(view));
            std::error_code ec;
            const fs::path dir = path_of(*folder) / "backdrops";
            fs::create_directories(dir, ec);
            file = utf8(dir / name);
        }
        it = files_.emplace(key, file).first;
    }
    if (it->second.empty()) {
        return {};
    }
    std::error_code ec;
    if (fs::exists(path_of(it->second), ec)) {
        return "file:" + it->second;
    }
    if (!running_ || running_->file != it->second) {
        if (!wanted_ || wanted_->file != it->second) {
            wanted_ = Want{{map, view}, it->second};
        }
    }
    return {};
}

void Backdrops::update(double now) {
    if (helper_) {
        const auto code = helper_->exit_code();
        if (!code) {
            return;
        }
        helper_.reset();
        std::error_code ec;
        const fs::path done = path_of(running_->file), made = path_of(running_->file + ".new.png");
        if (*code == 0) {
            fs::rename(made, done, ec);
        }
        if (*code != 0 || ec) { // not again in this run
            for (auto& [key, file] : files_) {
                if (file == running_->file) {
                    file.clear();
                }
            }
        }
        running_.reset();
    }
    if (!wanted_) {
        return;
    }
    if (wanted_->since < 0) {
        wanted_->since = now;
    }
    if (now - wanted_->since < 0.3) { // skipping through a list makes nothing
        return;
    }
    std::vector<std::string> folders{utf8(game_.base)};
    if (game_.active) {
        folders.push_back(utf8(game_.mods[game_.active].path));
    }
    const auto args = drivers::map_picture_command(utf8(game_.program), folders, wanted_->picture,
                                                   wanted_->file + ".new.png");
    if (auto started = drivers::BackgroundProcess::start(args)) {
        helper_ = std::move(*started);
        running_ = std::move(wanted_);
    } else {
        std::fprintf(stderr, "Menus: no picture of %s: %s\n", wanted_->picture.map.c_str(),
                     started.error().message.c_str());
        game_.program.clear();
    }
    wanted_.reset();
}

// --- The Esc menu

void PauseMenu::open(drivers::Renderer& renderer, bool network) {
    ui_.assets.bind(renderer); // not the frontend: the viewer keeps the window and the input
    network_ = network;
    open_ = true;
    page_ = Page::Menu;
    picture_wanted_ = false;
}

void PauseMenu::take_picture(model::Image picture) {
    picture_wanted_ = false;
    page_ = Page::Bug;
    ui_.bug.open(ui_, std::move(picture));
}

void PauseMenu::close() {
    if (open_) {
        ui_.assets.release();
        open_ = false;
    }
}

viewer::GameMenu::Choice PauseMenu::frame(const drivers::InputFrame& input, std::uint32_t width,
                                          std::uint32_t height) {
    ui_.begin(input, width, height);
    auto& kit = ui_.kit;
    if (page_ != Page::Menu) {
        if (page_ == Page::Errors) {
            script_errors();
        } else if (ui_.bug.draw(ui_)) {
            page_ = Page::Menu;
        }
        kit.end();
        if (!kit.copied().empty()) {
            ui_.assets.gpu().set_clipboard(kit.copied());
        }
        return Choice::None;
    }
    kit.fill(kit.screen(), ui::rgb(0x0f1214, 130), 0);
    kit.gradient({0, 0, kit.width() * 0.55f, kit.height()}, ui::rgb(0x0f1214, 225), ui::rgb(0x0f1214, 0));
    const float x = 96;
    kit.text({x, 86, x + 900, 196}, network_ ? "Menu" : "Paused", {.size = 92, .face = Face::Title});
    kit.text({x, 200, x + 900, 232}, network_ ? "The game goes on for everyone." : ui_.game.loading_title,
             {.size = 22, .color = color::kInk2});
    Choice choice = Choice::None;
    constexpr std::pair<const char*, Choice> kLines[] = {{"Continue", Choice::Continue},
                                                         {"Report a bug", Choice::None},
                                                         {"Main menu", Choice::Menu},
                                                         {"Quit to desktop", Choice::Desktop}};
    float y = 286;
    for (const auto& [name, what] : kLines) {
        if (ui_.menu_line(name, x, y)) {
            choice = what;
            picture_wanted_ = what == Choice::None; // the viewer takes it, then the bug report opens
        }
        y += 58;
    }
    if (const std::size_t count = crash::script_error_count(); count > 0) {
        y += 40;
        kit.text({x, y, x + 260, y + 50}, count == 1 ? "1 script error" : std::to_string(count) + " script errors",
                 {.size = 20, .color = color::kInk2});
        if (kit.button("Show", {x + 190, y, x + 310, y + 50})) {
            take_script_errors();
        }
    }
    kit.end();
    return choice;
}

void PauseMenu::take_script_errors() {
    errors_ = crash::script_errors();
    error_ = 0;
    page_ = Page::Errors;
}

// The errors on the left, the chosen one's code on the right.
void PauseMenu::script_errors() {
    auto& kit = ui_.kit;
    kit.fill(kit.screen(), color::kPanel, 0);
    kit.fill({0, 0, kit.width(), 124}, color::kFront, 0);
    if (ui_.header("Script errors")) {
        page_ = Page::Menu;
    }
    const float x = ui_.left(), right = ui_.right(), top = 160, bottom = ui_.bottom(), split = x + 480;
    const auto& all = errors_.list();
    const auto place = [](const crash::ScriptError& e) {
        std::string name = e.file.empty() ? "Unknown script" : e.file.substr(e.file.find_last_of("/\\:") + 1);
        return e.line > 0 ? name + ":" + std::to_string(e.line) : name;
    };

    float shift = kit.begin_scroll("errors", {x, top, split, bottom});
    float y = top;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const UiRect r{x, y + shift, split - 20, y + shift + 76};
        kit.push_id(i);
        const auto hit = kit.hit("error", r);
        kit.pop_id();
        if (hit.clicked) {
            error_ = i;
        }
        kit.fill(r, i == error_ ? color::kRaise2 : kit.shade(hit));
        if (i == error_) {
            kit.fill({r.x0, r.y0, r.x0 + 5, r.y1}, color::kSignal, 0);
        }
        kit.text({r.x0 + 20, r.y0 + 8, r.x1 - 90, r.y0 + 40}, place(all[i]), {.size = 20, .face = Face::Strong});
        kit.text({r.x0 + 20, r.y0 + 40, r.x1 - 16, r.y0 + 68}, all[i].text, {.size = 17, .color = color::kInk2});
        if (all[i].count > 1) {
            kit.text({r.x1 - 90, r.y0 + 8, r.x1 - 16, r.y0 + 40}, std::to_string(all[i].count) + "x",
                     {.size = 17, .color = color::kInk2, .h = HAlign::Right});
        }
        y += 84;
    }
    kit.end_scroll(y);

    if (error_ < all.size()) {
        const crash::ScriptError& e = all[error_];
        const UiRect well{split + 16, top, right, bottom};
        kit.fill(well, color::kWell);
        const float in = well.x0 + 28, out = well.x1 - 36;
        shift = kit.begin_scroll(std::to_string(error_), {well.x0, well.y0 + 4, well.x1, well.y1 - 4});
        y = top + 24;
        const auto paragraph = [&](const std::string& words, const ui::Text& style) {
            const float h = kit.text_height(words, out - in, style);
            kit.text({in, y + shift, out, y + shift + h}, words, style);
            y += h + 8;
        };
        paragraph(e.text, {.size = 22, .face = Face::Strong, .v = VAlign::Top, .wrap = true});
        paragraph(e.file, {.size = 18, .color = color::kInk2, .v = VAlign::Top, .wrap = true});
        if (!e.running.empty()) {
            paragraph("Running: " + e.running, {.size = 18, .color = color::kInk2, .v = VAlign::Top, .wrap = true});
        }
        y += 16;
        int number = e.code.first_line;
        for (const std::string& line : e.code.lines) {
            const bool failed = number == e.line;
            const float row = y + shift;
            if (failed) {
                kit.fill({well.x0 + 12, row, out + 12, row + 28}, color::kRaise);
            }
            kit.text({in, row, in + 52, row + 28}, std::to_string(number),
                     {.size = 17, .color = failed ? color::kInk : color::kDim, .h = HAlign::Right});
            const auto indent = std::min(line.find_first_not_of(' '), line.size());
            kit.text({in + 72 + 7 * static_cast<float>(indent), row, out, row + 28}, std::string_view(line).substr(indent),
                     {.size = 17, .color = failed ? color::kInk : color::kInk2});
            y += 28;
            ++number;
        }
        kit.end_scroll(y + 16);
    }

    float at = x;
    if (kit.button("Open folder", ui_.footer_button(at, 160))) {
        if (const auto file = crash::save_script_errors(); !file.empty()) {
            drivers::open_folder(utf8(file.parent_path()));
        }
    }
    if (kit.button(kit.time() < copied_until_ ? "Copied" : "Copy", ui_.footer_button(at, 130))) {
        ui_.assets.gpu().set_clipboard(crash::script_error_report());
        copied_until_ = kit.time() + 2;
    }

    const crash::ScriptSending sending = crash::script_sending();
    const float foot = kit.height() - 86;
    const bool done = sending.left == 0 && sending.sent > 0;
    if (kit.button(done ? "Sent" : "Send", {right - 130, foot, right, foot + 50}, ui::Look::Main,
                   !sending.busy && !done)) {
        crash::send_script_errors();
    }
    kit.text({right - 420, foot, right - 230, foot + 50}, "Always send", {.size = 19, .h = HAlign::Right});
    if (kit.toggle("always", {right - 214, foot + 9, right - 154, foot + 41}, ui_.game.prefs.send_script_errors)) {
        ui_.game.save_preferences();
        crash::always_send_script_errors(ui_.game.prefs.send_script_errors);
    }
    std::string state = sending.busy ? "Sending the errors with their code."
                        : done       ? "Sent. Thank you!"
                        : sending.last != crash::Answer::None && sending.last != crash::Answer::Taken
                            ? crash::explain(sending.last)
                            : "Send gives us the errors with their code.";
    if (!sending.busy && !done && sending.sent > 0) {
        state = std::to_string(sending.sent) + " sent. " + state;
    }
    kit.text({at + 12, foot, right - 400, foot + 50}, state, {.size = 18, .color = color::kInk2});
}

// --- Loading

void ModernLoading::open(drivers::Renderer& renderer, viewer::AssetLoader& loader, viewer::GpuAssets& gpu) {
    ui_.bind(renderer);
    ui_.shown_ = 0;
    view_.reset();
    image_.clear();
    static std::uint32_t pick = std::random_device{}();
    pick += 7;
    // One of the mod's list that is there; empty: none.
    const auto one_of = [&](std::vector<std::string> list) {
        std::erase_if(list, [&](const auto& path) { return !ui_.game.files.exists(path); });
        return list.empty() ? std::string() : list[pick % list.size()];
    };
    const auto& mine = ui_.game.mods[ui_.game.active].info.loading;
    image_ = one_of(mine.images);
    draw({"Starting", {}, 0.02f});
    if (!image_.empty()) {
        start_ = last_ = ui_.now();
        return;
    }
    std::string vehicle = one_of(mine.vehicles);
    if (vehicle.empty()) {
        vehicle = viewer::LoadingView::choose(loader, pick);
    }
    if (!vehicle.empty()) {
        view_ = std::make_unique<viewer::LoadingView>();
        if (auto opened = view_->open(loader, gpu, renderer, vehicle); !opened) {
            std::fprintf(stderr, "Loading screen: %s: %s\n", vehicle.c_str(), opened.error().message.c_str());
            view_.reset();
        }
    }
    start_ = last_ = ui_.now();
}

void ModernLoading::ground() {
    ui_.kit.fill(ui_.kit.screen(), ui::rgb(0x0f1214), 0);
    if (!image_.empty()) {
        ui_.kit.picture(ui_.kit.screen(), image_, true);
    }
}

void ModernLoading::show(const viewer::SetupProgress& progress, bool may_cancel) {
    cancelled_ = false;
    if (!ui_.gpu_ || !ui_.begin()) {
        return;
    }
    auto& kit = ui_.kit;
    if (!view_) {
        ground();
    }
    ui_.loading_page(progress);
    if (may_cancel) {
        cancelled_ = kit.button("Cancel", {kit.width() - 204, 40, kit.width() - 64, 84}) || kit.escape();
    }
    if (!view_) {
        ui_.end();
        return;
    }
    const double now = ui_.now();
    const auto frame = view_->frame(now - start_, now - last_, ui_.shown_ >= 0.45f, ui_.width_, ui_.height_);
    last_ = now;
    ui_.end(frame, view_->list(), view_->shadows());
}

void ModernLoading::draw(const viewer::SetupProgress& progress) {
    show(progress, false);
}

void ModernLoading::close() {
    view_.reset();
    ui_.release();
}

Result<model::Image> ModernLoading::capture(const viewer::SetupProgress& progress, double seconds) {
    if (!ui_.begin()) {
        return make_error("closed");
    }
    if (!view_) {
        ground();
    }
    ui_.loading_page(progress);
    if (!view_) {
        return ui_.capture();
    }
    // Shadows are built over a few frames.
    for (int i = 40; i > 0; --i) {
        const auto frame = view_->frame(seconds - i * 0.016, 0.016, false, ui_.width_, ui_.height_);
        (void)ui_.gpu_->draw_to_image(frame, view_->list(), ui_.width_, ui_.height_, view_->shadows());
    }
    const auto frame = view_->frame(seconds, 0.016, ui_.shown_ >= 0.45f, ui_.width_, ui_.height_);
    return ui_.capture(frame, view_->list(), view_->shadows());
}

bool ModernLoading::wait(const std::function<bool(viewer::SetupProgress&)>& poll) {
    viewer::SetupProgress progress;
    while (poll(progress)) {
        show(progress, true);
        if (cancelled_ || ui_.game.quit) {
            return false;
        }
        progress = {};
    }
    return true;
}

} // namespace oe::game
