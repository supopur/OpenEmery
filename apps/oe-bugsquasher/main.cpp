// The window after a crash. The game and the editor start it with --watch and it sleeps until they end
// (docs/crash-reports.md).
#include "page.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/drivers/soft_window.hpp"
#include "oe/render/soft_ui.hpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <future>
#include <string_view>

namespace oe::bugsquasher {
namespace {

namespace fs = std::filesystem;
using ui::modern::Input;
using ui::modern::Kit;

fs::path path_of(std::string_view s) {
    return std::u8string(s.begin(), s.end());
}
std::string utf8(const fs::path& path) {
    const auto s = path.u8string();
    return {s.begin(), s.end()};
}

model::Image blank(int width, int height) {
    model::Image image{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), {}};
    image.rgba.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 255);
    return image;
}

Input input_of(const drivers::SoftInput& in) {
    using drivers::SoftKey;
    static constexpr std::pair<SoftKey, Input::Key> kKeys[] = {
        {SoftKey::Tab, Input::Next},         {SoftKey::BackTab, Input::Previous}, {SoftKey::Up, Input::Up},
        {SoftKey::Down, Input::Down},        {SoftKey::Left, Input::Left},        {SoftKey::Right, Input::Right},
        {SoftKey::Enter, Input::Enter},      {SoftKey::Space, Input::Space},      {SoftKey::Escape, Input::Escape},
        {SoftKey::Backspace, Input::Backspace}, {SoftKey::Delete, Input::Delete}, {SoftKey::Home, Input::Home},
        {SoftKey::End, Input::End},          {SoftKey::SelectAll, Input::SelectAll}, {SoftKey::Copy, Input::Copy},
        {SoftKey::Cut, Input::Cut},          {SoftKey::Paste, Input::Paste}};
    Input out;
    out.mouse_x = in.mouse_x;
    out.mouse_y = in.mouse_y;
    out.left_down = in.down;
    out.left_pressed = in.pressed;
    out.left_released = in.released;
    out.wheel = in.wheel;
    out.text = in.text;
    for (const SoftKey key : in.keys) {
        for (const auto& [from, to] : kKeys) {
            if (from == key) {
                out.keys[to] = true;
            }
        }
    }
    if (out.keys[Input::Paste]) {
        out.clipboard = drivers::clipboard_text();
    }
    return out;
}

// The page as a picture, for checking its look.
int screenshot(crash::Report& report, const std::string& file, bool details, int scale) {
    Assets assets;
    Page page(report, assets);
    page.show_report(details);
    Kit kit;
    const int w = kWidth * scale, h = kHeight * scale;
    const Input none;
    for (int i = 0; i < 2; ++i) { // the second knows how far the report scrolls
        begin(kit, assets, none, w, h, 0);
        page.draw(kit);
        kit.end();
    }
    model::Image picture = blank(w, h);
    render::draw_ui(kit.list(), assets.textures(), picture);
    const auto png = codec::image::write_png(picture);
    if (!png) {
        return 1;
    }
    std::ofstream out(path_of(file), std::ios::binary);
    out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
    return out ? 0 : 1;
}

int run(crash::Report& report, const fs::path& record) {
    // Before the window: closing that leaves this program to finish what it is sending.
    std::future<crash::Answer> answer;
    auto window = drivers::SoftWindow::create("OpenEmery Bug Squasher", kWidth, kHeight);
    if (!window) {
        std::fprintf(stderr, "%s\n", window.error().message.c_str());
        return 1;
    }
    crash::mark_shown(record); // without a window the next start of the program tries again
    Assets assets;
    Page page(report, assets);
    Kit kit;
    model::Image picture;
    const auto start = std::chrono::steady_clock::now();
    const auto write = [&] {
        const auto saved = crash::save(report);
        if (!saved) {
            page.failed("The report could not be saved.");
        }
        return saved.ok();
    };
    write();
    drivers::SoftInput in;
    std::string written; // what the player wrote that is in the file
    for (;;) {
        int w = 0, h = 0;
        (*window)->pixels(w, h);
        if (w <= 0 || h <= 0) {
            in = (*window)->wait(200);
            if (in.quit) {
                break;
            }
            continue;
        }
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (answer.valid() && answer.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            page.answered(answer.get());
        }
        const Input input = input_of(in);
        begin(kit, assets, input, w, h, now);
        const Action action = in.quit ? Action::Close : page.draw(kit);
        kit.end();
        if (!kit.copied().empty()) {
            drivers::set_clipboard_text(kit.copied());
        }
        if (action != Action::None && report.player != written) {
            written = report.player;
            write();
        }
        if (action == Action::Close) {
            break;
        }
        if (action == Action::Restart) {
            if (drivers::start_program(report.restart)) {
                break;
            }
            page.failed(report.name + " did not start.");
        } else if (action == Action::Send) {
            answer = std::async(std::launch::async, [report] { return crash::send(report); });
            page.sending();
        } else if (action == Action::Copy) {
            drivers::set_clipboard_text(crash::to_text(report));
            page.copied(now);
        } else if (action == Action::Folder && !drivers::open_folder(utf8(report.folder))) {
            page.failed("The folder did not open.");
        }
        if (static_cast<int>(picture.width) != w || static_cast<int>(picture.height) != h) {
            picture = blank(w, h);
        }
        render::draw_ui(kit.list(), assets.textures(), picture);
        (*window)->show(picture);
        (*window)->set_text_input(kit.typing());
        // A page that changed by a click is drawn once more right away.
        const bool again = in.pressed || in.released || !in.keys.empty();
        in = (*window)->wait(again ? 15 : 300);
    }
    return 0;
}

int start(int argc, char** argv) {
    const std::string_view mode = argc > 2 ? argv[1] : "";
    std::string file;
    bool details = false;
    int scale = 1;
    if (mode == "--screenshot" && argc > 3) {
        file = argv[2];
        for (int i = 4; i < argc; ++i) {
            details |= std::string_view(argv[i]) == "--details";
            scale = std::string_view(argv[i]) == "--large" ? 2 : scale;
        }
    } else if (mode != "--watch" && mode != "--open") {
        std::puts("OpenEmery and OpenEmery Editor start this program themselves.\n"
                  "oe-bugsquasher --open <session record>\n"
                  "oe-bugsquasher --screenshot <file.png> <session record> [--details] [--large]");
        return argc > 1 ? 1 : 0;
    }
    const fs::path record = path_of(file.empty() ? argv[2] : argv[3]);
    std::error_code ec;
    if (mode == "--watch" && !crash::wait_for_crash(record)) {
        fs::remove(record, ec);
        return 0;
    }
    auto report = crash::read_record(record);
    if (!report) {
        std::fprintf(stderr, "%s: %s\n", utf8(record).c_str(), report.error().message.c_str());
        return 1;
    }
    crash::add_system_facts(*report);
    if (!file.empty()) {
        return screenshot(*report, file, details, scale);
    }
    // In the file before the window: whatever happens next, the report is there.
    if (const auto saved = crash::save(*report); !saved) {
        std::fprintf(stderr, "%s\n", saved.error().message.c_str());
    }
    const int result = run(*report, record);
    if (result == 0) {
        fs::remove(record, ec);
    }
    return result;
}

} // namespace
} // namespace oe::bugsquasher

int main(int argc, char** argv) {
    return oe::bugsquasher::start(argc, argv);
}
