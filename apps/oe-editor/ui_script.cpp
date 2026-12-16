#include "ui_script.hpp"

#include "editor_app.hpp"
#include "log.hpp"

#include "imgui.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace oe::editor_app {
namespace {

struct Rect {
    ImVec2 min, max;
    int frame = 0;
};
bool g_marking = false;
std::unordered_map<std::string, Rect> g_marks;

// A command that has not come true after this long, and this many frames, never will.
constexpr auto kPatience = std::chrono::seconds(60);
constexpr int kPatientFrames = 100;

// Where the widget was in the last frame.
const Rect* find_mark(const std::string& name) {
    const auto at = g_marks.find(name);
    return at != g_marks.end() && at->second.frame >= ImGui::GetFrameCount() - 1 ? &at->second : nullptr;
}

} // namespace

void ui_mark(const std::string& name) {
    if (g_marking && ImGui::IsItemVisible()) {
        g_marks[name] = {ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetFrameCount()};
    }
}

Result<void> UiScript::load(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) {
        return make_error("cannot read the script");
    }
    std::string line;
    for (int n = 1; std::getline(in, line); ++n) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const auto space = line.find(' ');
        commands_.push_back(
            {n, line.substr(0, space), space == std::string::npos ? "" : line.substr(space + 1)});
    }
    g_marking = true;
    return {};
}

bool UiScript::step(EditorApp& app, const Log& log) {
    if (failed_ || at_ >= commands_.size()) {
        return false;
    }
    const Command& c = commands_[at_];
    ImGuiIO& io = ImGui::GetIO();
    const auto done = [&] {
        std::fprintf(stderr, "ui-script %d: %s %s\n", c.line, c.name.c_str(), c.rest.c_str());
        ++at_;
        phase_ = waited_ = 0;
    };
    const auto fail = [&](const std::string& why) {
        std::fprintf(stderr, "ui-script %d: FAILED: %s %s: %s\n", c.line, c.name.c_str(), c.rest.c_str(),
                     why.c_str());
        failed_ = true;
    };
    const auto given_up = [&] {
        if (waited_++ == 0) {
            waiting_since_ = std::chrono::steady_clock::now();
        }
        return waited_ > kPatientFrames && std::chrono::steady_clock::now() - waiting_since_ > kPatience;
    };
    const auto wait_for = [&](bool is_true) {
        if (is_true) {
            done();
        } else if (given_up()) {
            fail("never true");
        }
    };

    if (c.name == "click" || c.name == "double-click") {
        std::istringstream args(c.rest);
        std::string mark;
        float fx = 0.5f, fy = 0.5f;
        args >> mark >> fx >> fy;
        if (!args) {
            fx = fy = 0.5f;
        }
        const bool twice = c.name == "double-click";
        // Move there, wait for hover, press, release (and again), then let it take effect.
        const int release = twice ? 5 : 3;
        if (phase_ == 0) {
            const Rect* r = find_mark(mark);
            if (!r) {
                if (given_up()) {
                    fail("no such widget");
                }
                return !failed_;
            }
            io.AddMousePosEvent(r->min.x + (r->max.x - r->min.x) * fx, r->min.y + (r->max.y - r->min.y) * fy);
        } else if (phase_ == 2 || (twice && phase_ == 4)) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        } else if (phase_ == 3 || (twice && phase_ == 5)) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        }
        if (++phase_ > release + 3) {
            done();
        }
    } else if (c.name == "type") {
        if (phase_ == 0) {
            io.AddInputCharactersUTF8(c.rest.c_str());
        }
        if (++phase_ > 3) {
            done();
        }
    } else if (c.name == "key") {
        const bool all = c.rest == "select-all";
        const ImGuiKey key = c.rest == "enter"       ? ImGuiKey_Enter
                             : c.rest == "escape"    ? ImGuiKey_Escape
                             : c.rest == "backspace" ? ImGuiKey_Backspace
                             : all                   ? ImGuiKey_A
                                                     : ImGuiKey_None;
        if (key == ImGuiKey_None) {
            fail("unknown key");
        } else if (phase_ < 2) {
            if (all) {
                // As a keyboard sends it: ImGui makes its Cmd into Ctrl on macOS.
                io.AddKeyEvent(io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, phase_ == 0);
            }
            io.AddKeyEvent(key, phase_ == 0);
            ++phase_;
        } else if (++phase_ > 4) {
            done();
        }
    } else if (c.name == "folder") {
        app.script_folder_choice(c.rest);
        done();
    } else if (c.name == "wait" || c.name == "gone") {
        wait_for((find_mark(c.rest) != nullptr) == (c.name == "wait"));
    } else if (c.name == "project") {
        const std::string folder = app.project_folder();
        wait_for(c.rest == "none" ? folder.empty() : folder.find(c.rest) != std::string::npos);
    } else if (c.name == "log") {
        bool found = false;
        for (const std::string& line : log.lines()) {
            found = found || line.find(c.rest) != std::string::npos;
        }
        wait_for(found);
    } else if (c.name == "selected") {
        const std::string name = app.selected_name();
        wait_for(c.rest == "none" ? name.empty() : name.find(c.rest) != std::string::npos);
    } else if (c.name == "remember") {
        remembered_ = app.selected_name();
        if (remembered_.empty()) {
            fail("nothing is selected");
        } else {
            std::fprintf(stderr, "ui-script %d: remembering '%s'\n", c.line, remembered_.c_str());
            done();
        }
    } else if (c.name == "same" || c.name == "differs") {
        const bool is_true = (app.selected_name() == remembered_) == (c.name == "same");
        wait_for(is_true);
        if (failed_) {
            std::fprintf(stderr, "ui-script %d: selected is '%s'\n", c.line, app.selected_name().c_str());
        }
    } else if (c.name == "loaded") {
        wait_for(app.view_loaded());
    } else if (c.name == "settled") {
        wait_for(app.view_settled());
    } else if (c.name == "screenshot") {
        screenshot_ = c.rest;
        done();
    } else if (c.name == "frames") {
        if (++phase_ > std::atoi(c.rest.c_str())) {
            done();
        }
    } else {
        fail("unknown command");
    }
    return !failed_;
}

} // namespace oe::editor_app
