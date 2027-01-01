#include "studio_page.hpp"

#include "frontend.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <utility>

namespace oe::game {
namespace {

using ui::Face;
using ui::HAlign;
using ui::Look;
using ui::UiRect;
namespace color = ui::color;

constexpr float kTop = 126; // as the other pages' content
constexpr float kRowHeight = 88;
constexpr int kPicturesPerFrame = 2; // decoded

std::string date_of(const viewer::StudioFile& file) {
    const auto time = static_cast<std::time_t>(file.modified);
    std::tm parts{};
#ifdef _WIN32
    if (localtime_s(&parts, &time) != 0) {
        return {};
    }
#else
    if (!localtime_r(&time, &parts)) {
        return {};
    }
#endif
    char out[64]{};
    const std::size_t n = std::strftime(out, sizeof out, "%Y-%m-%d %H:%M", &parts);
    return std::string(out, n);
}

std::string length_of(double seconds) {
    if (!(seconds > 0) || seconds > 1e7) {
        return {};
    }
    const auto all = static_cast<long>(std::lround(seconds));
    const long rest = all % 60;
    return std::to_string(all / 60) + (rest < 10 ? ":0" : ":") + std::to_string(rest);
}

std::string size_of(std::uint64_t bytes) {
    char out[32]{};
    if (bytes < 1024 * 1024) {
        std::snprintf(out, sizeof out, "%u KB", static_cast<unsigned>((bytes + 1023) / 1024));
    } else {
        std::snprintf(out, sizeof out, "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    }
    return out;
}

// The installed mod a recording calls `name`: its folder, or its .oemod file. 0: none.
std::size_t find_mod(const Game& game, const std::string& name) {
    const std::string wanted = vfs::fold_case(name);
    for (std::size_t i = 1; i < game.mods.size(); ++i) {
        if (vfs::fold_case(utf8(game.mods[i].path.filename())) == wanted) {
            return i;
        }
    }
    for (std::size_t i = 1; i < game.mods.size(); ++i) {
        if (game.mods[i].packed && vfs::fold_case(utf8(game.mods[i].path.stem())) == wanted) {
            return i;
        }
    }
    return 0;
}

// A map's name without its mount, as the game's list has it.
std::string map_key(const std::string& map) {
    std::string key = vfs::fold_case(map.substr(map.find(':') + 1));
    std::replace(key.begin(), key.end(), '\\', '/');
    if (key.ends_with("/map.toml")) {
        key.replace(key.size() - 9, 9, ".oemap");
    }
    return key;
}

} // namespace

void open_studio_file(Game& game, const viewer::StudioFile& file,
                      const std::function<bool(std::size_t)>& mount) {
    game.message.clear();
    if (!file.problem.empty()) {
        game.message = file.problem;
        return;
    }
    std::vector<std::size_t> used;
    for (const auto& mod : file.info.mods) {
        const std::size_t at = find_mod(game, mod.name);
        if (!at) {
            game.message = "Missing mod: " + mod.name;
            return;
        }
        used.push_back(at);
    }
    const std::size_t wanted = used.empty() ? 0 : used.back();
    if (wanted != game.active) {
        const bool mounted = mount(wanted);
        game.page = Page::Studio; // mounting goes to the title
        if (!mounted) {
            return;
        }
    }
    const std::string key = map_key(file.info.map);
    const auto found = std::find_if(game.maps.begin(), game.maps.end(),
                                    [&](const auto& map) { return map_key(map) == key; });
    if (found == game.maps.end()) {
        game.message = "Missing map: " + file.info.map;
        return;
    }
    game.loading_title = "Studio";
    game.play_replay(*found, file.path, used);
}

void StudioPage::refresh() {
    started_ = true;
    if (loading_.valid()) {
        again_ = true;
        return;
    }
    loading_ = std::async(std::launch::async, [] { return viewer::list_studio_files(); });
}

void StudioPage::take_list() {
    if (!loading_.valid() || loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }
    files_ = loading_.get();
    listed_ = true;
    if (std::exchange(again_, false)) {
        refresh();
    }
}

void StudioPage::release(Frontend& frontend) {
    for (const auto& name : pictures_) {
        frontend.assets.forget_picture(name);
    }
    pictures_.clear();
}

const viewer::StudioFile* StudioPage::selected() const {
    const auto found =
        std::find_if(files_.begin(), files_.end(), [&](const auto& f) { return f.path == selected_; });
    return found == files_.end() ? nullptr : &*found;
}

StudioPage::Request StudioPage::draw(Frontend& frontend,
                                     const std::function<std::string(const std::string&)>& map_name) {
    Request out;
    if (!started_) {
        refresh();
    }
    take_list();
    Game& game = frontend.game;
    ui::Kit& kit = frontend.kit;
    const bool modal = dialog_ != Dialog::None;
    kit.block(modal);
    if (frontend.header("Studio")) {
        kit.block(false);
        out.back = true;
        return out;
    }
    const float x0 = frontend.left(), x1 = frontend.right();
    const UiRect list{x0, kTop, x1, frontend.bottom()};
    bool open = false;
    int decode = kPicturesPerFrame;
    const float dy = kit.begin_scroll("studio", list);
    float y = list.y0;
    for (const bool films : {true, false}) {
        bool headed = false;
        for (const auto& file : files_) {
            if (file.film != films) {
                continue;
            }
            if (!std::exchange(headed, true)) {
                kit.text({x0, y + dy, x1, y + dy + 34}, films ? "Films" : "Recordings",
                         {.size = 26, .face = Face::Title});
                y += 42;
            }
            const UiRect r{x0, y + dy, x1 - 16, y + dy + kRowHeight - 4};
            y += kRowHeight;
            if (r.y1 < list.y0 || r.y0 > list.y1) {
                continue;
            }
            const bool picked = file.path == selected_;
            kit.push_id(file.path);
            const auto h = kit.hit("file", r);
            kit.pop_id();
            kit.fill(r, picked ? color::kSignal : h.over ? color::kRaise2 : color::kPanel);
            if (h.focused) {
                kit.frame(r, color::kInk, 2);
            }
            if (h.clicked) {
                open = picked && kit.input().double_click && file.problem.empty();
                selected_ = file.path;
                game.message.clear();
            }
            const std::uint32_t ink = picked ? color::kDark : color::kInk;
            const std::uint32_t dim = picked ? color::kDark : color::kInk2;

            const UiRect thumb{r.x0 + 8, r.y0 + 6, r.x0 + 136, r.y0 + 78};
            bool shown = false;
            if (!file.info.picture.empty()) {
                const std::string name = "@studio/" + file.path + "#" + std::to_string(file.modified);
                if (!frontend.assets.holds(name) && decode > 0) {
                    --decode;
                    // A picture that cannot be read is remembered as missing by kit.picture below.
                    if (const auto pixels = codec::image::read_image(file.info.picture)) {
                        frontend.assets.put_picture(name, *pixels);
                    }
                    pictures_.insert(name);
                    shown = kit.picture(thumb, name, true);
                } else if (frontend.assets.holds(name)) {
                    shown = kit.picture(thumb, name, true);
                }
            }
            if (!shown) {
                kit.fill(thumb, color::kRaise);
            }

            const float right = r.x1;
            kit.text({r.x0 + 156, r.y0, right - 660, r.y1}, file.name,
                     {.size = 21, .color = ink, .face = Face::Strong});
            if (!file.problem.empty()) {
                kit.text({right - 640, r.y0, right - 16, r.y1}, file.problem,
                         {.size = 19, .color = picked ? color::kDark : color::kBad});
                continue;
            }
            kit.text({right - 640, r.y0, right - 420, r.y1},
                     file.info.map.empty() ? std::string() : map_name(file.info.map),
                     {.size = 19, .color = dim});
            kit.text({right - 410, r.y0, right - 320, r.y1}, length_of(file.info.length),
                     {.size = 19, .color = dim, .h = HAlign::Right});
            kit.text({right - 290, r.y0, right - 130, r.y1}, date_of(file), {.size = 19, .color = dim});
            kit.text({right - 120, r.y0, right - 16, r.y1}, size_of(file.bytes),
                     {.size = 19, .color = dim, .h = HAlign::Right});
        }
        y += headed ? 16.0f : 0.0f;
    }
    kit.end_scroll(y);
    if (files_.empty()) {
        kit.text({x0, list.y0, x1, list.y0 + 54}, listed_ ? "No recordings" : "Loading",
                 {.size = 22, .color = color::kInk2});
    }

    const viewer::StudioFile* file = selected();
    float x = x0;
    if (kit.button("Open", frontend.footer_button(x, 170), Look::Main, file && file->problem.empty())) {
        open = true;
    }
    if (kit.button("Rename", frontend.footer_button(x, 150), Look::Plain, file != nullptr) && file) {
        dialog_ = Dialog::Rename;
        name_ = file->name;
        kit.focus_field("studio name");
    }
    if (kit.button("Delete", frontend.footer_button(x, 150), Look::Plain, file != nullptr) && file) {
        dialog_ = Dialog::Delete;
    }
    frontend.message();
    kit.block(false);

    if (modal) {
        draw_dialog(frontend);
    } else if (open && file) {
        out.open = *file;
    }
    return out;
}

void StudioPage::draw_dialog(Frontend& frontend) {
    Game& game = frontend.game;
    ui::Kit& kit = frontend.kit;
    const viewer::StudioFile* file = selected();
    if (!file) { // gone with a new list
        dialog_ = Dialog::None;
        return;
    }
    if (dialog_ == Dialog::Delete) {
        const int answer = frontend.question("Delete file?", file->name, "Delete", "Keep");
        if (answer < 0) {
            return;
        }
        dialog_ = Dialog::None;
        if (answer == 1) {
            if (const auto done = viewer::trash_studio_file(file->path); !done) {
                game.message = done.error().message;
                return;
            }
            selected_.clear();
            refresh();
        }
        return;
    }
    kit.fill(kit.screen(), ui::rgb(0x0b0e10, 190), 0);
    const float w = 620, h = 240;
    const float x = (kit.width() - w) * 0.5f, y = (kit.height() - h) * 0.5f;
    kit.fill({x, y, x + w, y + h}, color::kPanel);
    kit.text({x + 36, y + 28, x + w - 36, y + 78}, "Rename", {.size = 40, .face = Face::Title});
    const bool entered =
        kit.field("studio name", {x + 36, y + 94, x + w - 36, y + 140}, name_, "Name", 100);
    const UiRect row{x + 36, y + h - 76, x + w - 36, y + h - 28};
    const bool sure =
        kit.button("Rename file", Frontend::row_button(row, 0, 2), Look::Main, !name_.empty()) ||
        (entered && !name_.empty());
    if (kit.button("Cancel", Frontend::row_button(row, 1, 2)) || kit.escape()) {
        dialog_ = Dialog::None;
        return;
    }
    if (!sure) {
        return;
    }
    dialog_ = Dialog::None;
    if (name_ == file->name) {
        return;
    }
    if (const auto done = viewer::rename_studio_file(file->path, name_); !done) {
        game.message = done.error().message;
        return;
    }
    const fs::path old = path_of(file->path);
    selected_ = utf8(old.parent_path() / path_of(name_ + utf8(old.extension())));
    refresh();
}

} // namespace oe::game
