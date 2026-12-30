// The window of the Windows installer. OpenEmery.iss starts it: before installing, before removing and
// after that. To install it runs the setup program again, silently, and shows how far that is.
#include "page.hpp"
#include "system.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <string_view>

namespace oe::setup {
namespace {

namespace fs = std::filesystem;
using ui::modern::Input;
using ui::modern::Kit;

// Exit codes, read by OpenEmery.iss.
constexpr int kOk = 0, kNo = 1, kNoGame = 2, kRunning = 3;

fs::path path_of(std::string_view s) {
    return std::u8string(s.begin(), s.end());
}
std::string utf8(const fs::path& path) {
    const auto s = path.u8string();
    return {s.begin(), s.end()};
}

bool has_game(const fs::path& folder) {
    std::error_code ec;
    return !folder.empty() && (fs::is_regular_file(folder / "Data/UI/Game/MainMenu/mainmenu.xml", ec) ||
                               fs::is_regular_file(folder / "UI/Game/MainMenu/mainmenu.xml", ec));
}

fs::path find_game(const std::string& id) {
    for (auto& folder : game_candidates(id)) {
        if (has_game(folder)) {
            return folder.make_preferred();
        }
    }
    return {};
}

struct Options {
    std::string mode, id = "OpenEmery", version, setup, game, file, screen;
    bool large = false;
};

class Window {
  public:
    explicit Window(const Options& options) : options_(options), app_(app_folder(options.id)) {}

    int run() {
        std::error_code ec;
        state_.version = options_.version;
        state_.with_editor = fs::exists(app_ / "oe-editor.exe", ec);
        if (options_.mode == "--install") {
            state_.old_version = installed_version(options_.id);
            state_.with_editor |= state_.old_version.empty();
            state_.game = utf8(find_game(options_.id));
        } else {
            state_.removing = true;
            state_.screen = options_.mode == "--remove" ? Screen::Remove : Screen::Gone;
        }
        auto window = drivers::SoftWindow::create("OpenEmery Setup", soft_app::kWidth, soft_app::kHeight);
        if (!window) {
            std::fprintf(stderr, "%s\n", window.error().message.c_str());
            return kNo;
        }
        window_ = window->get();
        soft_app::Assets assets;
        Page page(assets);
        Kit kit;
        model::Image picture;
        const auto start = std::chrono::steady_clock::now();
        drivers::SoftInput in;
        while (!result_) {
            follow();
            if (in.folder) {
                chosen(*in.folder);
            }
            int w = 0, h = 0;
            window_->pixels(w, h);
            const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            const Input input = soft_app::input_of(in);
            if (w > 0 && h > 0) {
                soft_app::begin(kit, assets, input, w, h, now);
                act(page.draw(kit, state_));
                if (kit.escape() && state_.screen != Screen::Work) {
                    act(Action::Close);
                }
                kit.end();
                soft_app::show(*window_, kit, assets, picture, w, h);
            }
            if (in.quit) {
                act(state_.screen == Screen::Work ? Action::Cancel : Action::Close);
            }
            const bool again = in.pressed || in.released || !in.keys.empty();
            in = window_->wait(again ? 15 : job_ ? 40 : 300);
        }
        return *result_;
    }

  private:
    void act(Action action) {
        switch (action) {
        case Action::None:
            break;
        case Action::Close:
            result_ = state_.removing && state_.screen != Screen::Gone ? kNo : kOk;
            break;
        case Action::Choose:
            window_->ask_folder(state_.wrong.empty() ? state_.game : state_.wrong);
            break;
        case Action::Install:
            if (in_use(app_)) {
                state_.screen = Screen::Running;
            } else {
                install();
            }
            break;
        case Action::Cancel:
            // Setup cannot be stopped halfway without its window. It ends, and is then undone.
            if (state_.old_version.empty()) {
                cancelled_ = true;
                state_.phase = "cancel";
            }
            break;
        case Action::Play:
        case Action::Edit: {
            // Not in the setup program's temporary folder: that is deleted now.
            std::error_code ec;
            fs::current_path(app_, ec);
            drivers::start_program({utf8(app_ / (action == Action::Play ? "oe-game.exe" : "oe-editor.exe"))});
            result_ = kOk;
            break;
        }
        case Action::Remove:
            if (in_use(app_)) {
                state_.screen = Screen::Running;
            } else {
                result_ = kOk;
            }
            break;
        }
    }

    void chosen(const std::string& folder) {
        if (state_.screen != Screen::Start) {
            return;
        }
        state_.wrong = has_game(path_of(folder)) ? "" : folder;
        if (state_.wrong.empty()) {
            state_.game = folder;
        }
    }

    void install() {
        static int round = 0;
        std::error_code ec;
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        progress_ = fs::temp_directory_path(ec) /
                    ("oe-setup-" + std::to_string(ticks) + "-" + std::to_string(++round) + ".txt");
        // A path that ends in a backslash would swallow the quote after it on the way back to us.
        const std::string game = state_.game + (state_.game.ends_with('\\') ? "." : "");
        std::vector<std::string> arguments{"/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/GAME=" + game,
                                           "/PROGRESS=" + utf8(progress_)};
        if (!state_.with_editor) {
            arguments.emplace_back("/NOEDITOR");
        }
        state_.percent = 0;
        state_.phase.clear();
        job_ = Job::start(path_of(options_.setup), arguments);
        state_.screen = job_ ? Screen::Work : Screen::Failed;
    }

    // Where the silent setup is. Its file has lines such as "42 editor", the last one counts.
    void follow() {
        if (!job_) {
            return;
        }
        if (!removing_) {
            std::ifstream file(progress_);
            int percent = 0;
            std::string phase;
            while (file >> percent >> phase) {
                state_.percent = std::clamp(percent, state_.percent, 100);
                if (!cancelled_) {
                    state_.phase = phase;
                }
            }
        }
        const auto code = job_->exit_code();
        if (!code) {
            return;
        }
        std::error_code ec;
        fs::remove(progress_, ec);
        job_.reset();
        if (removing_) {
            result_ = kOk;
        } else if (cancelled_ && *code == 0) {
            removing_ = true;
            job_ = Job::start(app_folder(options_.id) / "unins000.exe",
                              {"/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"});
            if (!job_) {
                result_ = kOk;
            }
        } else if (cancelled_) {
            result_ = kOk;
        } else {
            app_ = app_folder(options_.id);
            state_.screen = *code == 0 ? Screen::Done : Screen::Failed;
        }
    }

    const Options& options_;
    fs::path app_, progress_;
    State state_;
    drivers::SoftWindow* window_ = nullptr;
    std::unique_ptr<Job> job_;
    bool cancelled_ = false, removing_ = false;
    std::optional<int> result_;
};

int screenshot(const Options& options) {
    State s;
    s.version = "0.1.4";
    s.game = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\911 - First Responders";
    State update = s;
    update.old_version = "0.1.3";
    std::map<std::string, State> screens;
    screens["start"] = s;
    screens["update"] = update;
    screens["again"] = update;
    screens["again"].old_version = s.version;
    screens["none"] = s;
    screens["none"].game.clear();
    screens["wrong"] = s;
    screens["wrong"].wrong = "D:\\Games\\Mods";
    screens["wrong"].with_editor = false;
    const auto at = [&](const char* name, Screen screen) -> State& {
        State& state = screens[name] = s;
        state.screen = screen;
        return state;
    };
    at("work", Screen::Work).percent = 42;
    at("done", Screen::Done);
    at("open", Screen::Running);
    at("failed", Screen::Failed);
    at("remove", Screen::Remove);
    at("gone", Screen::Gone);
    const auto found = screens.find(options.screen);
    if (found == screens.end()) {
        for (const auto& [name, state] : screens) {
            std::puts(name.c_str());
        }
        return kNo;
    }
    soft_app::Assets assets;
    Page page(assets);
    return soft_app::screenshot(options.file, options.large ? 2 : 1, assets,
                                [&](Kit& kit) { page.draw(kit, found->second); });
}

int start(int argc, char** argv) {
    Options o;
    o.mode = argc > 1 ? argv[1] : "";
    for (int i = 2; i < argc; ++i) {
        const std::string_view name = argv[i];
        const std::map<std::string_view, std::string*> values{{"--id", &o.id},       {"--version", &o.version},
                                                              {"--setup", &o.setup}, {"--game", &o.game},
                                                              {"--file", &o.file},   {"--screen", &o.screen}};
        const auto value = values.find(name);
        if (value != values.end() && i + 1 < argc) {
            *value->second = argv[++i];
        }
        o.large |= name == "--large";
    }
    // Without a window, for silent setups: whether they can go on, and where the game is.
    if (o.mode == "--check" || o.mode == "--closed" || o.mode == "--remember") {
        if (o.mode != "--remember" && in_use(app_folder(o.id))) {
            return kRunning;
        }
        if (o.mode == "--closed") {
            return kOk;
        }
        fs::path game = o.game.empty() ? find_game(o.id) : path_of(o.game).lexically_normal();
        if (!game.has_filename() && game.has_relative_path()) {
            game = game.parent_path(); // without the separator at the end
        }
        if (!has_game(game)) {
            return kNoGame;
        }
        return o.mode == "--check" || remember_game(o.id, game) ? kOk : kNo;
    }
    if (o.mode == "--screenshot") {
        return screenshot(o);
    }
    if (o.mode == "--install" || o.mode == "--remove" || o.mode == "--removed") {
        return Window(o).run();
    }
    std::puts("The window of the OpenEmery installer, which starts it.\n"
              "oe-setup --screenshot --file <file.png> --screen <name> [--large]");
    return argc > 1 ? kNo : kOk;
}

} // namespace
} // namespace oe::setup

int main(int argc, char** argv) {
    return oe::setup::start(argc, argv);
}
