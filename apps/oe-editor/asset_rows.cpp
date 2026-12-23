#include "asset_rows.hpp"

#include "ui_script.hpp"

#include "oe/vfs/path.hpp"

#include "imgui.h"

namespace oe::editor_app {

bool asset_row(Thumbnails& thumbnails, const editor::AssetIndex& index, std::size_t asset, const char* name,
               const std::string& line, bool selected) {
    const float picture = 2.4f * ImGui::GetFontSize();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const bool clicked =
        ImGui::Selectable("##row", selected, ImGuiSelectableFlags_DontClosePopups, ImVec2(0, picture));
    if (ImGui::IsItemVisible()) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 to(from.x + picture, from.y + picture);
        const std::uint64_t image = asset < index.size() ? thumbnails.get(index, asset) : 0;
        if (image) {
            draw->AddImage(ImTextureRef(static_cast<ImTextureID>(image)), from, to);
        } else {
            draw->AddRectFilled(from, to, ImGui::GetColorU32(ImGuiCol_FrameBg));
        }
        const float x = to.x + ImGui::GetStyle().ItemSpacing.x;
        draw->AddText(ImVec2(x, from.y + picture / 2 - ImGui::GetTextLineHeight()),
                      ImGui::GetColorU32(ImGuiCol_Text), name);
        draw->AddText(ImVec2(x, from.y + picture / 2), ImGui::GetColorU32(ImGuiCol_TextDisabled), line.c_str());
    }
    return clicked;
}

std::int64_t asset_rows(Thumbnails& thumbnails, const editor::AssetIndex& index,
                        const std::vector<std::uint32_t>& list, const std::string& chosen, const std::string& mark,
                        const std::function<const char*(std::uint32_t)>& note) {
    std::int64_t clicked = -1;
    const std::string wanted = vfs::fold_case(vfs::parse(chosen).path);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(list.size()), 2.4f * ImGui::GetFontSize() + ImGui::GetStyle().ItemSpacing.y);
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const std::uint32_t at = list[static_cast<std::size_t>(i)];
            const editor::Asset& a = index.assets()[at];
            const std::string name(a.name());
            const std::size_t slash = a.path.find_last_of('/');
            std::string line = slash == std::string::npos ? std::string() : a.path.substr(0, slash);
            line += a.mod ? "  (mod)" : "";
            line += note ? note(at) : "";
            ImGui::PushID(static_cast<int>(at));
            if (asset_row(thumbnails, index, at, name.c_str(), line, vfs::fold_case(a.path) == wanted)) {
                clicked = at;
            }
            ui_mark(mark + a.path);
            ImGui::SetItemTooltip("%s", a.path.c_str());
            ImGui::PopID();
        }
    }
    if (list.empty()) {
        ImGui::TextDisabled("Nothing found");
    }
    return clicked;
}

} // namespace oe::editor_app
