#include "ui_script.hpp"

#include "editor_app.hpp"
#include "log.hpp"

#include "imgui.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace oe::editor_app {
namespace {

struct Rect {
    ImVec2 min, max;
    int frame = 0;
};
bool g_marking = false;
std::unordered_map<std::string, Rect> g_marks;

// The key of a name in a script, or none.
ImGuiKey key_of(const std::string& name) {
    static const std::pair<const char*, ImGuiKey> kKeys[] = {{"enter", ImGuiKey_Enter},
                                                             {"f1", ImGuiKey_F1},
                                                             {"f4", ImGuiKey_F4},
                                                             {"f9", ImGuiKey_F9},
                                                             {"escape", ImGuiKey_Escape},
                                                             {"backspace", ImGuiKey_Backspace},
                                                             {"delete", ImGuiKey_Delete},
                                                             {"space", ImGuiKey_Space},
                                                             {"tab", ImGuiKey_Tab},
                                                             {"up", ImGuiKey_UpArrow},
                                                             {"down", ImGuiKey_DownArrow},
                                                             {"left", ImGuiKey_LeftArrow},
                                                             {"right", ImGuiKey_RightArrow},
                                                             {"end", ImGuiKey_End},
                                                             {"pageup", ImGuiKey_PageUp},
                                                             {"home", ImGuiKey_Home},
                                                             {"pagedown", ImGuiKey_PageDown},
                                                             {"comma", ImGuiKey_Comma},
                                                             {"period", ImGuiKey_Period},
                                                             {"minus", ImGuiKey_Minus},
                                                             {"equal", ImGuiKey_Equal},
                                                             {"lbracket", ImGuiKey_LeftBracket},
                                                             {"rbracket", ImGuiKey_RightBracket}};
    if (name.size() == 1 && name[0] >= 'a' && name[0] <= 'z') {
        return static_cast<ImGuiKey>(ImGuiKey_A + (name[0] - 'a'));
    }
    if (name.size() == 1 && name[0] >= '0' && name[0] <= '9') {
        return static_cast<ImGuiKey>(ImGuiKey_0 + (name[0] - '0'));
    }
    if (name.size() == 4 && name.starts_with("kp_") && name[3] >= '0' && name[3] <= '9') {
        return static_cast<ImGuiKey>(ImGuiKey_Keypad0 + (name[3] - '0'));
    }
    for (const auto& [known, key] : kKeys) {
        if (name == known) {
            return key;
        }
    }
    return ImGuiKey_None;
}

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

void ui_mark_at(const std::string& name, float x, float y) {
    if (g_marking) {
        g_marks[name] = {ImVec2(x, y), ImVec2(x, y), ImGui::GetFrameCount()};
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

    // A view change under way ends before the next step, as for a person watching it.
    if (phase_ == 0 && waited_ == 0 && app.view_gliding()) {
        return true;
    }

    // "add-click" holds Ctrl (Cmd), "range-click" Shift, "menu-click" is the right button.
    if (c.name == "click" || c.name == "double-click" || c.name == "add-click" || c.name == "range-click" ||
        c.name == "menu-click") {
        std::istringstream args(c.rest);
        std::string mark;
        float fx = 0.5f, fy = 0.5f;
        args >> mark >> fx >> fy;
        if (!args) {
            // A whole widget name can contain spaces ("tool.add.Detail polygon").
            mark = c.rest;
            fx = fy = 0.5f;
        }
        const bool twice = c.name == "double-click";
        const int button = c.name == "menu-click" ? ImGuiMouseButton_Right : ImGuiMouseButton_Left;
        const ImGuiKey held = c.name == "range-click"    ? ImGuiMod_Shift
                              : c.name != "add-click"    ? ImGuiMod_None
                              : io.ConfigMacOSXBehaviors ? ImGuiMod_Super
                                                         : ImGuiMod_Ctrl;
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
            if (held != ImGuiMod_None) {
                io.AddKeyEvent(held, true);
            }
        } else if (phase_ == 2 || (twice && phase_ == 4)) {
            io.AddMouseButtonEvent(button, true);
        } else if (phase_ == 3 || (twice && phase_ == 5)) {
            io.AddMouseButtonEvent(button, false);
        } else if (phase_ == release + 1 && held != ImGuiMod_None) {
            io.AddKeyEvent(held, false);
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
        // "ctrl+shift+z"; "select-all" is "ctrl+a".
        std::string chord = c.rest == "select-all" ? "ctrl+a" : c.rest;
        std::vector<ImGuiKey> mods;
        for (std::size_t plus; (plus = chord.find('+')) != std::string::npos; chord.erase(0, plus + 1)) {
            const std::string mod = chord.substr(0, plus);
            // As a keyboard sends it: ImGui makes its Cmd into Ctrl on macOS.
            mods.push_back(mod == "shift"             ? ImGuiMod_Shift
                           : mod == "alt"             ? ImGuiMod_Alt
                           : io.ConfigMacOSXBehaviors ? ImGuiMod_Super
                                                      : ImGuiMod_Ctrl);
        }
        const ImGuiKey key = key_of(chord);
        if (key == ImGuiKey_None) {
            fail("unknown key");
        } else if (phase_ < 2) {
            for (const ImGuiKey mod : mods) {
                io.AddKeyEvent(mod, phase_ == 0);
            }
            io.AddKeyEvent(key, phase_ == 0);
            ++phase_;
        } else if (++phase_ > 4) {
            done();
        }
    } else if (c.name == "scroll") { // "mark h v [alt+][shift|ctrl]": two fingers, or a wheel's notches
        std::istringstream args(c.rest);
        std::string mark, held;
        float h = 0, v = 0;
        args >> mark >> h >> v >> held;
        const bool alt = held.starts_with("alt");
        if (alt) held.erase(0, held.size() > 3 ? 4 : 3); // "alt", "alt+shift", "alt+ctrl"
        if (alt && (phase_ == 1 || phase_ == 5)) io.AddKeyEvent(ImGuiMod_Alt, phase_ == 1);
        const ImGuiKey mod = held == "shift"            ? ImGuiMod_Shift
                             : held != "ctrl"           ? ImGuiMod_None
                             : io.ConfigMacOSXBehaviors ? ImGuiMod_Super
                                                        : ImGuiMod_Ctrl;
        if (phase_ == 0) {
            const Rect* r = find_mark(mark);
            if (!r) {
                if (given_up()) {
                    fail("no such widget");
                }
                return !failed_;
            }
            io.AddMousePosEvent((r->min.x + r->max.x) / 2, (r->min.y + r->max.y) / 2);
            if (mod != ImGuiMod_None) {
                io.AddKeyEvent(mod, true);
            }
        } else if (phase_ == 3) {
            io.AddMouseWheelEvent(h, v);
        } else if (phase_ == 5 && mod != ImGuiMod_None) {
            io.AddKeyEvent(mod, false);
        }
        if (++phase_ > 7) {
            done();
        }
    } else if (c.name == "pinch") { // "mark scale"
        std::istringstream args(c.rest);
        std::string mark;
        float scale = 1;
        args >> mark >> scale;
        if (phase_ == 0) {
            const Rect* r = find_mark(mark);
            if (!r) {
                if (given_up()) {
                    fail("no such widget");
                }
                return !failed_;
            }
            io.AddMousePosEvent((r->min.x + r->max.x) / 2, (r->min.y + r->max.y) / 2);
        } else if (phase_ == 3) {
            app.pinch(scale);
        }
        if (++phase_ > 6) {
            done();
        }
    } else if (c.name == "camera") { // "remember", or "orbited", "panned", "zoomed", "still" since
        const auto now = app.camera_state();
        if (c.rest == "remember") {
            camera_ = now ? std::optional(std::array<float, 6>{now->yaw, now->pitch, now->distance,
                                                               now->target.x, now->target.y, now->target.z})
                          : std::nullopt;
            now ? done() : fail("no view");
            return !failed_;
        }
        bool is_true = false;
        if (now && camera_) {
            const auto& was = *camera_;
            const bool orbited = std::abs(now->yaw - was[0]) + std::abs(now->pitch - was[1]) > 1e-3f;
            const bool zoomed = std::abs(now->distance - was[2]) > was[2] * 1e-3f;
            const bool panned = std::abs(now->target.x - was[3]) + std::abs(now->target.y - was[4]) +
                                    std::abs(now->target.z - was[5]) >
                                0.5f;
            // "lifted": panned up or down only; "slid": panned over the ground only.
            const bool along = std::abs(now->target.x - was[3]) + std::abs(now->target.y - was[4]) > 0.5f;
            const bool high = std::abs(now->target.z - was[5]) > 0.5f;
            // A zoom first puts the pivot on the ground, along the view: only sideways is a pan.
            const float dx = now->target.x - was[3], dy = now->target.y - was[4], dz = now->target.z - was[5];
            const float ax = std::sin(was[0]) * std::cos(was[1]), ay = std::cos(was[0]) * std::cos(was[1]),
                        az = -std::sin(was[1]);
            const float ahead = dx * ax + dy * ay + dz * az;
            const bool sideways =
                std::abs(dx - ahead * ax) + std::abs(dy - ahead * ay) + std::abs(dz - ahead * az) > 0.5f;
            const bool pan_only = panned && !orbited && !zoomed;
            is_true = c.rest == "orbited"  ? orbited && !zoomed && !panned
                      : c.rest == "panned" ? pan_only
                      : c.rest == "lifted" ? pan_only && high && !along
                      : c.rest == "slid"   ? pan_only && along && !high
                      : c.rest == "zoomed" ? zoomed && !orbited && !sideways
                      : c.rest == "moved"  ? orbited || zoomed || panned
                                           : c.rest == "still" && !orbited && !zoomed && !panned;
        }
        wait_for(is_true);
    } else if (c.name == "drag") {
        // Press at the mark, move by dx dy in a few steps, let go. "middle": that button;
        // "shift", "ctrl", "alt": held meanwhile.
        std::istringstream args(c.rest);
        std::string mark, held;
        float dx = 0, dy = 0;
        args >> mark >> dx >> dy;
        int button = ImGuiMouseButton_Left;
        std::vector<ImGuiKey> mods;
        while (args >> held) {
            if (held == "middle") {
                button = ImGuiMouseButton_Middle;
            } else if (held == "shift") {
                mods.push_back(ImGuiMod_Shift);
            } else if (held == "ctrl") {
                mods.push_back(io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl);
            } else if (held == "alt") {
                mods.push_back(ImGuiMod_Alt);
            }
        }
        constexpr int kSteps = 8;
        if (phase_ == 0) {
            const Rect* r = find_mark(mark);
            if (!r) {
                if (given_up()) {
                    fail("no such widget");
                }
                return !failed_;
            }
            drag_from_ = {(r->min.x + r->max.x) / 2, (r->min.y + r->max.y) / 2};
            io.AddMousePosEvent(drag_from_.first, drag_from_.second);
            for (const ImGuiKey mod : mods) {
                io.AddKeyEvent(mod, true);
            }
        } else if (phase_ == 2) {
            io.AddMouseButtonEvent(button, true);
        } else if (phase_ >= 4 && phase_ < 4 + kSteps) {
            const float t = static_cast<float>(phase_ - 3) / kSteps;
            io.AddMousePosEvent(drag_from_.first + dx * t, drag_from_.second + dy * t);
        } else if (phase_ == 5 + kSteps) {
            io.AddMouseButtonEvent(button, false);
        } else if (phase_ == 7 + kSteps) {
            for (const ImGuiKey mod : mods) {
                io.AddKeyEvent(mod, false);
            }
        }
        if (++phase_ > 9 + kSteps) {
            done();
        }
    } else if (c.name == "surfaces") {
        wait_for(app.view() && static_cast<long long>(app.view()->visible_surface_count()) ==
                                   static_cast<long long>(remembered_surfaces_) + std::atoi(c.rest.c_str()));
    } else if (c.name == "look") { // "x y metres": at that place of the map, so much of it across
        float x = 0, y = 0, across = 0;
        if (std::sscanf(c.rest.c_str(), "%f %f %f", &x, &y, &across) != 3 || !app.view()) {
            fail("needs x, y and metres");
            return false;
        }
        const float z = app.view()->terrain_height(x, y).value_or(0), half = across * 25;
        app.view()->frame_box({{x - half, y - half, z}, {x + half, y + half, z}});
        done();
    } else if (c.name == "hover") { // "mark x y"
        std::istringstream args(c.rest);
        std::string mark;
        float fx = 0.5f, fy = 0.5f;
        args >> mark >> fx >> fy;
        if (const Rect* r = find_mark(mark)) {
            io.AddMousePosEvent(r->min.x + (r->max.x - r->min.x) * fx, r->min.y + (r->max.y - r->min.y) * fy);
            if (++phase_ > 3) done();
        } else if (given_up()) {
            fail("no such widget");
        }
    } else if (c.name == "roads") { // so many pieces of road
        const std::size_t now = app.view() ? app.view()->roads().segments.size() : 0;
        wait_for(std::to_string(now) == c.rest);
        if (failed_) std::fprintf(stderr, "ui-script %d: there are %zu roads\n", c.line, now);
    } else if (c.name == "objects") { // "+1": one more than at "remember"
        wait_for(static_cast<long long>(app.object_count()) ==
                 static_cast<long long>(remembered_count_) + std::atoi(c.rest.c_str()));
        if (failed_) {
            std::fprintf(stderr, "ui-script %d: there are %zu objects\n", c.line, app.object_count());
        }
    } else if (c.name == "moved" || c.name == "unmoved") {
        const auto now = app.selected_position();
        const bool same = now && remembered_at_ && *now == *remembered_at_;
        wait_for(now && remembered_at_ && same == (c.name == "unmoved"));
    } else if (c.name == "offset") { // "x y z": the selection is that far from where it was, in units
        Vec3 by{};
        const bool read = std::sscanf(c.rest.c_str(), "%f %f %f", &by.x, &by.y, &by.z) == 3;
        const auto now = app.selected_position();
        const auto near = [](float a, float b) { return std::abs(a - b) < 0.6f; };
        wait_for(read && now && remembered_at_ && near(now->x - remembered_at_->x, by.x) &&
                 near(now->y - remembered_at_->y, by.y) && near(now->z - remembered_at_->z, by.z));
        if (failed_ && now && remembered_at_) {
            std::fprintf(stderr, "ui-script %d: moved by %.1f %.1f %.1f\n", c.line,
                         now->x - remembered_at_->x, now->y - remembered_at_->y, now->z - remembered_at_->z);
        }
    } else if (c.name == "edited") {
        wait_for(app.map_edited() == (c.rest == "yes"));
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
        remembered_count_ = app.object_count();
        remembered_surfaces_ = app.view() ? app.view()->visible_surface_count() : 0;
        remembered_at_ = app.selected_position();
        if (remembered_.empty() && c.rest != "any") {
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
        if (app.view_settled()) {
            done();
        } else if (given_up()) {
            fail("still waiting for " + app.unsettled());
        }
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
