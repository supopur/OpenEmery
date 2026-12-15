#include "debug_hud.hpp"

#include "imgui.h"

#include <algorithm>
#include <cctype>

namespace oe::viewer {

void DebugHud::add_panel(std::string menu, DrawFn draw, bool open_by_default) {
    std::string menu_name = "Panels";
    std::string title = menu;
    if (const auto slash = menu.find('/'); slash != std::string::npos) {
        menu_name = menu.substr(0, slash);
        title = menu.substr(slash + 1);
    }
    if (std::find(menus_.begin(), menus_.end(), menu_name) == menus_.end()) {
        menus_.push_back(menu_name);
    }
    panels_.push_back({std::move(menu_name), std::move(title), std::move(draw), open_by_default});
}

bool DebugHud::open(std::string_view title) {
    for (auto& panel : panels_) {
        if (std::equal(panel.title.begin(), panel.title.end(), title.begin(), title.end(),
                       [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); })) {
            panel.open = true;
            return true;
        }
    }
    return false;
}

void DebugHud::frame(DebugContext& ctx) {
    if (!visible_) {
        return;
    }
    if (ImGui::BeginMainMenuBar()) {
        for (const auto& menu_name : menus_) {
            if (ImGui::BeginMenu(menu_name.c_str())) {
                for (auto& panel : panels_) {
                    if (panel.menu == menu_name) {
                        ImGui::MenuItem(panel.title.c_str(), nullptr, &panel.open);
                    }
                }
                ImGui::EndMenu();
            }
        }
        if (ImGui::MenuItem("Hide all")) {
            for (auto& panel : panels_) {
                panel.open = false;
            }
        }
        ImGui::EndMainMenuBar();
    }
    for (auto& panel : panels_) {
        if (!panel.open) {
            continue;
        }
        if (ImGui::Begin(panel.title.c_str(), &panel.open)) {
            panel.draw(ctx);
        }
        ImGui::End();
    }
}

} // namespace oe::viewer
