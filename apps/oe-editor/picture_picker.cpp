#include "picture_picker.hpp"

#include "widgets.hpp"

#include "oe/codec/native/material.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <vector>

namespace oe::editor_app {
namespace {

// What `set` calls the asset, or "" if it does not offer it.
std::string value_of(const editor::Asset& a, PickSet set, bool materials) {
    if (set == PickSet::Textures) {
        return a.kind == model::AssetKind::Texture ? a.path : std::string();
    }
    if (materials) {
        return a.kind == model::AssetKind::Material ? a.path : std::string();
    }
    return a.kind == model::AssetKind::Texture ? surface_picture_name(a.path) : std::string();
}

// The tiles of the open popup; true when one was clicked.
bool tiles(const editor::AssetIndex* assets, Thumbnails* thumbnails, PickSet set, std::string& value,
           const char* none) {
    // One popup is open at a time: they share the state.
    static std::array<char, 96> query{};
    static bool materials = true;
    static std::vector<std::uint32_t> found;
    static std::string searched;
    static const editor::AssetIndex* of = nullptr;
    static int kind = -1;
    const bool appearing = ImGui::IsWindowAppearing();
    if (appearing) {
        query = {};
        materials = set != PickSet::Surface || value.empty() || codec::native::is_material_path(value);
    }
    bool changed = false;
    if (set == PickSet::Surface) {
        if (toggle_button("Materials", materials)) {
            materials = true;
        }
        ImGui::SameLine(0, 1);
        if (toggle_button("Pictures", !materials)) {
            materials = false;
        }
        ImGui::SameLine();
    } else {
        materials = set == PickSet::Materials;
    }
    if (appearing) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", "Search", query.data(), query.size());
    if (none && ImGui::Selectable(none)) {
        value.clear();
        changed = true;
    }
    if (!assets) {
        ImGui::TextDisabled("Listing...");
        return changed;
    }
    const std::string wanted = vfs::fold_case(query.data());
    const int now = static_cast<int>(set) * 2 + (materials ? 1 : 0);
    if (appearing || wanted != searched || of != assets || kind != now) {
        searched = wanted;
        of = assets;
        kind = now;
        found.clear();
        for (std::uint32_t i = 0; i < assets->assets().size(); ++i) {
            const editor::Asset& a = assets->assets()[i];
            if (!value_of(a, set, materials).empty() &&
                (wanted.empty() || vfs::fold_case(a.path).find(wanted) != std::string::npos)) {
                found.push_back(i);
            }
        }
    }
    const float em = ImGui::GetFontSize();
    const float side = std::floor(4 * em);
    const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
    if (ImGui::BeginChild("tiles", ImVec2(0, 18 * em))) {
        const int columns = std::max(
            1, static_cast<int>((ImGui::GetContentRegionAvail().x + spacing.x) / (side + spacing.x)));
        ImGuiListClipper clipper;
        clipper.Begin((static_cast<int>(found.size()) + columns - 1) / columns, side + spacing.y);
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                for (int column = 0; column < columns; ++column) {
                    const std::size_t n = static_cast<std::size_t>(row) * static_cast<std::size_t>(columns) +
                                          static_cast<std::size_t>(column);
                    if (n >= found.size()) {
                        break;
                    }
                    if (column > 0) {
                        ImGui::SameLine();
                    }
                    const editor::Asset& a = assets->assets()[found[n]];
                    const std::string name = value_of(a, set, materials);
                    ImGui::PushID(static_cast<int>(found[n]));
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    if (ImGui::Selectable("##tile", name == value, 0, ImVec2(side, side))) {
                        value = name;
                        changed = true;
                    }
                    ImGui::SetItemTooltip("%s", a.path.c_str());
                    if (ImGui::IsItemVisible()) {
                        ImDrawList* draw = ImGui::GetWindowDrawList();
                        const ImVec2 to(at.x + side, at.y + side);
                        if (const std::uint64_t image = thumbnails ? thumbnails->get(*assets, found[n]) : 0) {
                            draw->AddImage(ImTextureRef(static_cast<ImTextureID>(image)), at, to);
                        } else {
                            draw->AddRectFilled(at, to, ImGui::GetColorU32(ImGuiCol_FrameBg), 4);
                        }
                    }
                    ImGui::PopID();
                }
            }
        }
        if (found.empty()) {
            ImGui::TextDisabled("No matches");
        }
    }
    ImGui::EndChild();
    return changed;
}

} // namespace

std::string surface_picture_name(std::string_view path) {
    const std::string folded = vfs::fold_case(path);
    constexpr std::string_view kTextures = "textures/", kDetail = "textures/detailpoly/";
    if (folded.starts_with(kDetail)) {
        return std::string(path.substr(kDetail.size()));
    }
    return folded.starts_with(kTextures) ? std::string(path.substr(kTextures.size())) : std::string();
}

bool picture_popup(const char* id, const editor::AssetIndex* assets, Thumbnails* thumbnails, PickSet set,
                   std::string& value, const char* none) {
    ImGui::SetNextWindowSize(ImVec2(22 * ImGui::GetFontSize(), 0));
    if (!ImGui::BeginPopup(id)) {
        return false;
    }
    const bool changed = tiles(assets, thumbnails, set, value, none);
    if (changed) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return changed;
}

bool picture_picker(const char* id, const editor::AssetIndex* assets, Thumbnails* thumbnails, PickSet set,
                    std::string& value, const char* none) {
    const std::string preview = value.empty() ? std::string(none ? none : "Choose...")
                                : codec::native::is_material_path(value)
                                    ? codec::native::material_name(value)
                                    : value;
    ImGui::SetNextWindowSizeConstraints(ImVec2(22 * ImGui::GetFontSize(), 0), ImVec2(FLT_MAX, FLT_MAX));
    if (!ImGui::BeginCombo(id, preview.c_str(), ImGuiComboFlags_HeightLargest)) {
        return false;
    }
    const bool changed = tiles(assets, thumbnails, set, value, none);
    if (changed) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndCombo();
    return changed;
}

std::optional<std::string> accept_picture_drop(PickSet set) {
    std::optional<std::string> out;
    if (!ImGui::BeginDragDropTarget()) {
        return out;
    }
    const auto text = [](const ImGuiPayload* p) {
        return std::string(static_cast<const char*>(p->Data), static_cast<std::size_t>(p->DataSize));
    };
    if (set != PickSet::Textures) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kMaterialPayload)) {
            out = text(p);
        }
    }
    if (set != PickSet::Materials) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kTexturePayload)) {
            std::string path = text(p);
            if (set == PickSet::Surface) {
                path = surface_picture_name(path);
            }
            if (!path.empty()) {
                out = std::move(path);
            }
        }
    }
    ImGui::EndDragDropTarget();
    return out;
}

} // namespace oe::editor_app
