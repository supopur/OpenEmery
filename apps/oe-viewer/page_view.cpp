#include "page_view.hpp"

#include "engine_data.hpp"

#include "oe/codec/image/image.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <utility>

namespace oe::viewer {
namespace {

std::vector<std::uint8_t> read_font(const char* name) {
    std::ifstream in(engine_data_dir() / "OpenEmery/UI/Fonts" / name, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// A file of the engine's interface, which a mod replaces by one of the same path; empty if there is none.
std::vector<std::uint8_t> engine_file(const std::string& path) {
    if (!path.starts_with("OpenEmery/UI/") || path.find("..") != std::string::npos) {
        return {};
    }
    std::ifstream in(engine_data_dir() / std::filesystem::path(std::u8string(path.begin(), path.end())),
                     std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
std::optional<model::Image> engine_picture(const std::string& path) {
    const auto data = engine_file(path);
    if (data.empty()) {
        return std::nullopt;
    }
    auto picture = codec::image::read_image(data);
    return picture ? std::optional(std::move(*picture)) : std::nullopt;
}

// "unit:<name>" of ui::HudData, or empty.
std::string_view unit_name(std::string_view path) {
    const std::size_t at = path.rfind("unit:");
    const std::string_view name = at == std::string_view::npos ? std::string_view() : path.substr(at + 5);
    return name.find_first_of("/\\:") == std::string_view::npos && name.find("..") == std::string_view::npos
               ? name
               : std::string_view();
}

// The original's big pictures fill 110 x 95 of 128 x 128: just that, in the middle of a picture shaped as those
// drawn from models (640 x 400, people 320 x 268).
model::Image cut_portrait(const model::Image& from, bool vehicle) {
    const std::uint32_t w = std::max(1u, from.width * 110 / 128), h = std::max(1u, from.height * 95 / 128);
    model::Image out;
    out.height = h;
    out.width = std::max(w, vehicle ? h * 640 / 400 : h * 320 / 268);
    out.rgba.assign(std::size_t{out.width} * h * 4, 0);
    const std::size_t left = (out.width - w) / 2;
    for (std::size_t y = 0; y < h; ++y) {
        const auto row = from.rgba.begin() + static_cast<std::ptrdiff_t>(y * from.width * 4);
        std::copy_n(row, w * 4, out.rgba.begin() + static_cast<std::ptrdiff_t>((y * out.width + left) * 4));
    }
    return out;
}

bool verbose() {
    static const bool on = std::getenv("OE_VIEWER_VERBOSE") != nullptr;
    return on;
}

void say(const char* what, std::vector<float>& ms) {
    if (ms.empty()) {
        return;
    }
    std::sort(ms.begin(), ms.end());
    double sum = 0;
    for (const float v : ms) {
        sum += v;
    }
    std::fprintf(stderr, "pages: %-6s mean %.3f ms, median %.3f, 99%% %.3f, max %.3f (%zu frames)\n", what,
                 sum / static_cast<double>(ms.size()), ms[ms.size() / 2], ms[ms.size() * 99 / 100], ms.back(), ms.size());
}

} // namespace

PageView::~PageView() {
    if (host_ && verbose()) {
        say("script", script_ms_);
        say("layout", layout_ms_);
        say("draw", draw_ms_);
        std::fprintf(stderr, "pages: %zu loaded, scripts hold %.2f MB, %zu sounds played\n", host_->size(),
                     static_cast<double>(script_bytes_) / (1 << 20), sounds_played_);
    }
    host_.reset(); // stops its sounds, which are members here
}

void PageView::set_audio(audio::Engine* engine) {
    if (audio_ && audio_ != engine) {
        for (const Sound& s : sounds_) {
            audio_->stop(s.voice);
        }
        sounds_.clear();
    }
    audio_ = engine;
}

void PageView::play(std::uint32_t id, const std::string& path, float volume, bool loop) {
    if (!audio_) {
        return;
    }
    if (!library_) {
        library_ = std::make_shared<audio::SoundLibrary>(
            loader_.vfs(), [](const std::string& line) { std::fprintf(stderr, "page: %s\n", line.c_str()); });
    }
    Sound s;
    s.id = id;
    s.volume = volume;
    s.loop = loop;
    s.file = std::make_shared<Sound::File>();
    loader_.run([file = s.file, library = library_, path] {
        file->clip = library->clip("mod:" + path);
        file->ready.store(true, std::memory_order_release);
    });
    sounds_.push_back(std::move(s));
}

void PageView::stop(std::uint32_t id) {
    for (const Sound& s : sounds_) {
        if (s.id == id && audio_) {
            audio_->stop(s.voice);
        }
    }
    std::erase_if(sounds_, [id](const Sound& s) { return s.id == id; });
}

void PageView::update_sounds() {
    for (Sound& s : sounds_) {
        if (audio_ && s.file && s.file->ready.load(std::memory_order_acquire)) {
            audio::VoiceParams params;
            params.bus = audio::Bus::Interface;
            params.volume = s.volume;
            params.loop = s.loop;
            s.voice = audio_->play(s.file->clip, params);
            s.file.reset();
            sounds_played_ += s.voice.valid() ? 1 : 0;
        }
    }
    std::erase_if(sounds_, [this](const Sound& s) { return !s.file && (!audio_ || !audio_->playing(s.voice)); });
}

void PageView::draw(render::UiDrawList& list) {
    if (!host_) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    host_->draw(list);
    if (verbose()) {
        draw_ms_.push_back(std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
}

// The panels of the interface are files of their own: "<!--include minimap.html-->" in one of its pages.
std::optional<std::string> PageView::read(const std::string& path) {
    std::optional<std::string> text;
    if (const auto bytes = loader_.read("mod:" + path)) {
        text.emplace(bytes->begin(), bytes->end());
    } else if (const auto own = engine_file(path); !own.empty()) {
        text.emplace(own.begin(), own.end());
    }
    constexpr std::string_view kFolder = "OpenEmery/UI/Hud/", kStart = "<!--include ", kEnd = "-->";
    if (!text || !path.starts_with(kFolder)) {
        return text;
    }
    if (path.ends_with("/bar.css")) {
        *text += style_;
    } else if (path.ends_with("/bar.html")) {
        for (std::size_t at = 0; (at = text->find(kStart, at)) != std::string::npos;) {
            const std::size_t name = at + kStart.size(), end = text->find(kEnd, name);
            if (end == std::string::npos) {
                break;
            }
            const std::string part = read(std::string(kFolder) + text->substr(name, end - name)).value_or("");
            text->replace(at, end + kEnd.size() - at, part);
            at += part.size();
        }
    }
    return text;
}

void PageView::open() {
    webui::PageServices services;
    services.read = [this](const std::string& path) { return read(path); };
    services.picture = [this](const std::string& path) -> std::optional<model::Image> {
        if (const std::string_view name = unit_name(path); !name.empty()) {
            std::ifstream in(units_ / std::filesystem::path(std::u8string(name.begin(), name.end())), std::ios::binary);
            const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            auto image = codec::image::read_image(data);
            return image ? std::optional(std::move(*image)) : std::nullopt;
        }
        if (const std::size_t old = path.find("old:"); old != std::string::npos && path.size() > old + 6) {
            const auto t = loader_.texture(path.substr(old + 6));
            const model::Image from = t && t->ok() ? (t->image ? *t->image : t->picture()) : model::Image();
            return from.valid() ? std::optional(cut_portrait(from, path[old + 4] == 'v')) : std::nullopt;
        }
        const auto t = loader_.texture("mod:" + path);
        if (!t || !t->ok()) {
            return engine_picture(path);
        }
        model::Image image = t->image ? *t->image : t->picture();
        return image.valid() ? std::optional(std::move(image)) : std::nullopt;
    };
    services.create_texture = [this](std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> rgba) {
        model::Image image;
        image.width = width;
        image.height = height;
        image.rgba.assign(rgba.begin(), rgba.end());
        const auto made = renderer_.create_texture(image, false);
        return made ? *made : 0u;
    };
    services.destroy_texture = [this](std::uint32_t texture) { renderer_.destroy_texture(texture); };
    services.play = [this](std::uint32_t id, const std::string& path, float volume, bool loop) {
        play(id, path, volume, loop);
    };
    services.stop = [this](std::uint32_t id) { stop(id); };
    services.log = [this](const std::string& line) {
        std::fprintf(stderr, "page: %s\n", line.c_str());
        loader_.warn("page: " + line);
    };
    std::vector<webui::PageFont> fonts;
    fonts.push_back({"Sofia Sans", false, read_font("SofiaSansSemiCondensed-Regular.ttf")});
    fonts.push_back({"Sofia Sans", true, read_font("SofiaSansSemiCondensed-SemiBold.ttf")});
    fonts.push_back({"Sofia Sans Condensed", true, read_font("SofiaSansExtraCondensed-Bold.ttf")});
    std::erase_if(fonts, [](const webui::PageFont& f) { return f.data.empty(); });
    host_ = std::make_unique<webui::PageHost>(std::move(services), std::move(fonts));
}

void PageView::set_own(const std::string& path, const std::vector<model::UiRow>& rows, bool visible) {
    if (!host_) {
        if (!visible) {
            return;
        }
        open();
    }
    host_->set_own_page(path, rows, visible);
}

void PageView::frame(const std::shared_ptr<const model::ScriptUiView>& view, const drivers::InputFrame& input,
                     bool enabled, float width, float height, float scale, std::vector<std::string> keys,
                     GameLink* game) {
    own_actions_.clear();
    if (!host_) {
        if (!view || std::none_of(view->widgets.begin(), view->widgets.end(), [](const model::Widget& w) {
                return w.kind == model::WidgetKind::Document;
            })) {
            return;
        }
        open();
    }
    webui::PageInput in;
    in.mouse_x = input.mouse_x;
    in.mouse_y = input.mouse_y;
    in.left_down = input.left_button || input.left_pressed; // a tap goes down and up in one frame
    in.right_down = input.right_button || input.right_pressed;
    in.wheel = input.wheel;
    in.enabled = enabled;
    in.shift = input.is_held(drivers::Key::Shift);
    in.ctrl = input.is_held(drivers::Key::Ctrl) || input.is_held(drivers::Key::Cmd);
    in.typed = input.typed;
    in.keys = std::move(keys);
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    update_sounds();
    actions_.clear();
    host_->update(view, in, width, height, scale, seconds, actions_);
    if (verbose()) {
        script_ms_.push_back(static_cast<float>(host_->stats().script_ms));
        layout_ms_.push_back(static_cast<float>(host_->stats().layout_ms));
        if (script_ms_.size() % 256 == 0) {
            script_bytes_ = host_->script_bytes();
        }
    }
    for (webui::PageAction& a : actions_) {
        if (a.document == webui::PageHost::kOwnPage) {
            own_actions_.push_back(std::move(a));
        } else if (game) {
            game->command(sim::cmd::UiAction{a.document, a.request, std::move(a.name), std::move(a.arguments)});
        }
    }
}

} // namespace oe::viewer
