#include "background.hpp"
#include "game.hpp"
#include "loading_art.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/vfs/path.hpp"
#include "oe/model/vehicle_type.hpp"
#include "system_font.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace oe::game {
namespace {
constexpr auto kCyan = IM_COL32(107, 251, 255, 255);
constexpr auto kBlue = IM_COL32(185, 234, 255, 255);
constexpr auto kGold = IM_COL32(255, 230, 124, 255);
constexpr auto kDim = IM_COL32(140, 170, 190, 255);
constexpr auto kShadow = IM_COL32(0, 12, 38, 220);
constexpr auto kWindow = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                         ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
constexpr std::size_t kMaxDeployment = 64; // vehicles sent in at the start of a mission
// The text page over the campaign's background, on the menu's 1024 x 768 layout, and its gradient.
constexpr float kReportLeft = 236, kReportTop = 252, kReportRight = 788, kReportBottom = 486;
constexpr auto kReportTopLeft = IM_COL32(19, 90, 142, 255), kReportTopRight = IM_COL32(14, 86, 139, 255);
constexpr auto kReportBottomRight = IM_COL32(7, 45, 80, 255), kReportBottomLeft = IM_COL32(9, 54, 91, 255);

// The vehicles the deployment page may offer. The server refuses at the start what needs a target
// (server.cpp call_unit): units called to a target, and water bombers.
std::vector<const model::UnitEntry*> deployable(const model::UnitCatalog& catalog,
                                                const codec::legacy::FileReader& read) {
    std::vector<const model::UnitEntry*> out;
    for (const auto& u : catalog.units) {
        if (!u.vehicle || u.hidden || u.target_only || u.prototype.empty()) continue;
        const auto data = codec::legacy::prototype_data(read, u.prototype);
        if (data.unit && data.unit->type == model::vehicle_type::kLf &&
            data.unit->mover_class == model::MoverClass::Airplane) {
            continue;
        }
        out.push_back(&u);
    }
    return out;
}
} // namespace

void style() {
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    auto& s = ImGui::GetStyle();
    s.FrameRounding = 2;
    s.GrabRounding = 2;
    s.WindowRounding = 3;
    s.ScrollbarRounding = 2;
    s.ScrollbarSize = 11;
    s.FrameBorderSize = 1;
    s.Colors[ImGuiCol_Border] = {0.26f, 0.62f, 0.86f, 0.72f};
    s.Colors[ImGuiCol_FrameBg] = {0.03f, 0.22f, 0.42f, 0.88f};
    s.Colors[ImGuiCol_FrameBgHovered] = {0.06f, 0.30f, 0.54f, 0.94f};
    s.Colors[ImGuiCol_FrameBgActive] = {0.08f, 0.36f, 0.62f, 1.0f};
    s.Colors[ImGuiCol_Button] = {0.04f, 0.31f, 0.54f, 0.95f};
    s.Colors[ImGuiCol_ButtonHovered] = {0.08f, 0.44f, 0.72f, 1.0f};
    s.Colors[ImGuiCol_ButtonActive] = {0.10f, 0.52f, 0.82f, 1.0f};
    s.Colors[ImGuiCol_CheckMark] = {0.42f, 0.94f, 1.0f, 1.0f};
    s.Colors[ImGuiCol_SliderGrab] = {0.36f, 0.82f, 1.0f, 1.0f};
    s.Colors[ImGuiCol_SliderGrabActive] = {0.60f, 0.95f, 1.0f, 1.0f};
    s.Colors[ImGuiCol_Header] = {0.04f, 0.45f, 0.74f, 0.78f};
    s.Colors[ImGuiCol_HeaderHovered] = {0.06f, 0.50f, 0.80f, 0.85f};
    s.Colors[ImGuiCol_HeaderActive] = {0.08f, 0.56f, 0.88f, 0.95f};
    s.Colors[ImGuiCol_ScrollbarBg] = {0.02f, 0.14f, 0.30f, 0.45f};
    s.Colors[ImGuiCol_ScrollbarGrab] = {0.10f, 0.48f, 0.78f, 0.92f};
    s.Colors[ImGuiCol_ScrollbarGrabHovered] = {0.20f, 0.62f, 0.90f, 1.0f};
    s.Colors[ImGuiCol_ScrollbarGrabActive] = {0.32f, 0.76f, 1.0f, 1.0f};
    s.Colors[ImGuiCol_PopupBg] = {0.03f, 0.18f, 0.34f, 0.96f};
    s.Colors[ImGuiCol_TextDisabled] = {0.58f, 0.74f, 0.86f, 1.0f};
}

bool input(const char* label, std::string& text, const char* hint, std::size_t max, bool secret) {
    std::array<char, 1025> buf{};
    max = std::min(max, buf.size() - 1);
    text.copy(buf.data(), max);
    if (!ImGui::InputTextWithHint(label, hint, buf.data(), max + 1,
                                  secret ? ImGuiInputTextFlags_Password : 0))
        return false;
    text = buf.data();
    return true;
}

Screen::~Screen() {
    for (auto& [_, picture] : images_)
        if (picture.id)
            gpu.destroy_ui_image(picture.id);
}

void Screen::begin() {
    if (!font) {
        auto* atlas = ImGui::GetIO().Fonts;
        if (const auto* bytes = viewer::menu_font()) {
            // ImGui owns this copy for the lifetime of the renderer.
            void* data = ImGui::MemAlloc(bytes->size());
            std::memcpy(data, bytes->data(), bytes->size());
            font = atlas->AddFontFromMemoryTTF(data, static_cast<int>(bytes->size()), 14);
        }
        if (!font)
            font = atlas->Fonts.front();
    }
    gpu.debug_ui_begin();
    const auto size = ImGui::GetIO().DisplaySize;
    scale = std::max(0.1f, std::min(size.x / 920, size.y / 690));
    origin = {(size.x - 1024 * scale) * 0.5f, (size.y - 679 * scale) * 0.5f};
    ImGui::SetNextWindowPos({});
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::Begin("##menu", nullptr, kWindow);
    ImGui::PopStyleVar();
    ImGui::PushFont(font, std::max(10.f, 12.5f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {4 * scale, 2 * scale});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {5 * scale, 3 * scale});
    ImGui::GetBackgroundDrawList()->AddRectFilledMultiColor({}, size, IM_COL32(7, 28, 49, 255),
                                                            IM_COL32(6, 23, 48, 255), IM_COL32(2, 7, 18, 255),
                                                            IM_COL32(2, 9, 21, 255));
    if (game.page != Page::Setup)
        image("MainMenu/bg_video");
}

void Screen::loading(const std::string& title) {
    begin();
    const auto key = vfs::fold_case(utf8(path_of(vfs::parse(game.loading_map).path).stem()));
    if (game.files.exists("mod:UI/Game/Loading/bg_" + key + ".dds"))
        image("Loading/bg_" + key);
    else
        image("Loading/bg_freeplay");
    image("Loading/background");
    label("Loading ...", 230, 260, 138, 28, 14.f, kCyan, 1);
    image("Loading/progressbar", 374, 272, 390, 7);
    label("Loading: " + title, 252, 360, 517, 30, 13.5f);
    if (game.active != 0)
        label(game.mods[game.active].info.name, 252, 394, 517, 22, 12.f, kBlue);
    end();
}

void Screen::end() {
    if (!game.message.empty()) {
        auto* draw = ImGui::GetForegroundDrawList();
        draw->AddRectFilled(point(240, 598), point(784, 650), IM_COL32(36, 12, 16, 245), 4 * scale);
        draw->AddRect(point(240, 598), point(784, 650), IM_COL32(220, 120, 90, 220), 4 * scale);
        auto p = point(252, 606);
        draw->AddText(font, 12.5f * scale, p, kGold, game.message.c_str(), nullptr, 520 * scale);
        at(240, 598);
        if (ImGui::InvisibleButton("dismiss", {544 * scale, 52 * scale}))
            game.message.clear();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
    ImGui::End();
    if (!game.screenshot.empty())
        return;
    if (auto result = gpu.draw_ui(); !result) {
        std::fprintf(stderr, "%s\n", result.error().message.c_str());
        game.quit = true;
    }
}

void Screen::at(float x, float y, float width) const {
    ImGui::SetCursorScreenPos(point(x, y));
    if (width > 0)
        ImGui::SetNextItemWidth(width * scale);
}

void Screen::image(const std::string& file, float x, float y, float w, float h, const Bytes* bytes) {
    const bool whole = bytes || file.starts_with("MainMenu/mm_icon");
    auto [it, added] = images_.try_emplace(file);
    auto& pic = it->second;
    if (added) {
        Bytes data;
        if (!bytes) {
            // Mods bring their own loading pictures; the menu stays the base game's.
            auto result = game.files.read((file.starts_with("Loading/") ? "mod:UI/Game/" : "base:UI/Game/") +
                                          file + ".dds");
            if (!result)
                return;
            data = std::move(*result);
            bytes = &data;
        }
        auto tex = codec::image::read_dds(*bytes);
        if (!tex)
            return;
        auto pixels = codec::image::decode_level(*tex, 1024);
        if (!pixels)
            return;
        auto id = gpu.create_ui_image(*pixels);
        if (!id)
            return;
        pic = {*id, static_cast<float>(pixels->width), static_cast<float>(pixels->height)};
    }
    if (pic.id) {
        auto* draw = ImGui::GetWindowDrawList();
        if (file == "MainMenu/bg_video") {
            // Stretch just the translucent edges of the fade to the window. Keep
            // the central logo at the same scale as the PDA on every aspect ratio.
            auto size = ImGui::GetIO().DisplaySize;
            float left = std::max(0.f, origin.x);
            float top = std::max(0.f, origin.y);
            float right = std::min(size.x, point(1024, 0).x);
            auto fade = IM_COL32(0, 0, 0, 161);
            draw->AddRectFilled({0, 0}, {size.x, top}, fade);
            draw->AddRectFilled({0, top}, {left, size.y}, fade);
            draw->AddRectFilled({right, top}, size, fade);
            draw->AddRectFilled({left, point(0, 768).y}, {right, std::max(size.y, point(0, 768).y)}, fade);
        }
        if (file.starts_with("Loading/bg_")) {
            // The scene behind the PDA, once, over the whole window.
            const auto [uv0, uv1] = viewer::loading_backdrop_uv(ImGui::GetIO().DisplaySize);
            draw->AddImage(pic.id, {}, ImGui::GetIO().DisplaySize, uv0, uv1);
            return;
        }
        ImVec2 uv = whole ? ImVec2(1, 1) : ImVec2(std::min(1.f, w / pic.w), std::min(1.f, h / pic.h));
        draw->AddImage(pic.id, point(x, y), point(x + w, y + h), {}, uv);
    }
}

void Screen::label(const std::string& text, float x, float y, float w, float h, float size, ImU32 color,
                   int align) const {
    float px = size * scale;
    auto extent = font->CalcTextSizeA(px, FLT_MAX, 0, text.c_str());
    if (extent.x > w * scale && w > 0) {
        px = std::max(px * 0.72f, px * w * scale / extent.x);
        extent = font->CalcTextSizeA(px, FLT_MAX, 0, text.c_str());
    }
    auto pos = point(x, y);
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(pos, point(x + w, y + h), true);
    if (align == 0)
        pos.x += std::max(0.f, (w * scale - extent.x) * 0.5f);
    else if (align > 0)
        pos.x += std::max(0.f, w * scale - extent.x);
    pos.y += (h * scale - extent.y) * 0.5f;
    draw->AddText(font, px, {pos.x + 1, pos.y + 1}, kShadow, text.c_str());
    draw->AddText(font, px, pos, color, text.c_str());
    draw->PopClipRect();
}

bool Screen::sprite_button(const char* id, const std::string& art, float x, float y, float w, float h,
                           bool enabled, bool selected, const char* on, const char* ov, const char* cl,
                           const char* dis) {
    at(x, y);
    ImGui::BeginDisabled(!enabled);
    bool clicked = ImGui::InvisibleButton(id, {w * scale, h * scale}, ImGuiButtonFlags_EnableNav);
    bool over = ImGui::IsItemHovered() || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused());
    const char* suffix = !enabled ? dis : (selected || ImGui::IsItemActive()) ? cl : over ? ov : on;
    image(art + suffix, x, y, w, h);
    ImGui::EndDisabled();
    return clicked;
}

bool Screen::main_button(const std::string& art, const std::string& title, float x, float y, bool enabled,
                         bool right_side) {
    at(x, y);
    ImGui::BeginDisabled(!enabled);
    bool clicked = ImGui::InvisibleButton(art.c_str(), {156 * scale, 43 * scale}, ImGuiButtonFlags_EnableNav);
    bool over = ImGui::IsItemHovered() || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused());
    const char* state = !enabled ? "_dis" : ImGui::IsItemActive() ? "_cl" : over ? "_ov" : "_on";
    image(art + state, x, y, 156, 43);
    // Matches mainmenu_templates.xml: left column right-aligned before the crosshair,
    // right column left-aligned after the crosshair, both in the upper text bar.
    ImU32 color = !enabled ? kDim : over ? IM_COL32_WHITE : IM_COL32(235, 244, 255, 235);
    if (right_side)
        label(title, x + 37, y + 11, 83, 18, 12.f, color, -1);
    else
        label(title, x + 36, y + 11, 84, 18, 12.f, color, 1);
    ImGui::EndDisabled();
    return clicked;
}

bool Screen::ok(const std::string& title, bool enabled) {
    bool clicked = sprite_button("##ok", "MainMenu/ok", 234, 502, 145, 35, enabled);
    bool over = ImGui::IsItemHovered() || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused());
    ImU32 color = !enabled ? kDim : over ? kGold : IM_COL32_WHITE;
    label(title, 242, 502, 100, 21, 13.5f, color, 1);
    return clicked;
}

bool Screen::back(const std::string& title) {
    bool clicked = sprite_button("##back", "MainMenu/cancel", 649, 502, 145, 35, true);
    bool over = ImGui::IsItemHovered() || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused());
    label(title, 683, 502, 100, 21, 13.5f, over ? kGold : IM_COL32_WHITE, -1);
    return clicked;
}

void Screen::panel(const std::string& background, const std::string& title) {
    image(background);
    if (!title.empty())
        label(title, 266, 194, 90, 20, 11.5f, IM_COL32_WHITE, 0);
}

bool Screen::pda_button(const char* title, float x, float y, float w, float h, bool enabled) const {
    at(x, y);
    ImGui::BeginDisabled(!enabled);
    bool clicked = ImGui::InvisibleButton(title, {w * scale, h * scale}, ImGuiButtonFlags_EnableNav);
    bool over = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    bool active = ImGui::IsItemActive();
    auto* draw = ImGui::GetWindowDrawList();
    ImVec2 p0 = point(x, y);
    ImVec2 p1 = point(x + w, y + h);
    ImU32 top = !enabled ? IM_COL32(14, 42, 68, 170)
                : active ? IM_COL32(28, 126, 196, 245)
                : over   ? IM_COL32(20, 108, 175, 235)
                         : IM_COL32(8, 62, 112, 225);
    ImU32 bot = !enabled ? IM_COL32(8, 28, 48, 170)
                : active ? IM_COL32(12, 78, 138, 245)
                : over   ? IM_COL32(8, 66, 120, 235)
                         : IM_COL32(3, 34, 68, 225);
    draw->AddRectFilledMultiColor(p0, p1, top, top, bot, bot);
    draw->AddRect(p0, p1, over ? IM_COL32(120, 220, 255, 235) : IM_COL32(72, 165, 220, 185), 2 * scale);
    label(title, x + 4, y, w - 8, h, 11.5f, !enabled ? kDim : over ? kGold : IM_COL32_WHITE, 0);
    ImGui::EndDisabled();
    return clicked;
}

void Screen::option_row_label(const char* title, float x, float y, float w, float h,
                              const char* tooltip) const {
    auto* draw = ImGui::GetWindowDrawList();
    ImVec2 p0{x, y};
    ImVec2 p1{x + w, y + h};
    draw->AddRectFilledMultiColor(p0, p1, IM_COL32(6, 52, 98, 235), IM_COL32(6, 52, 98, 235),
                                  IM_COL32(2, 26, 56, 245), IM_COL32(2, 26, 56, 245));
    draw->AddLine({p0.x, p0.y}, {p1.x, p0.y}, IM_COL32(70, 172, 230, 170));
    draw->AddLine({p0.x, p1.y - 1}, {p1.x, p1.y - 1}, IM_COL32(2, 14, 34, 210));
    float px = 11.5f * scale;
    auto extent = font->CalcTextSizeA(px, FLT_MAX, 0, title);
    if (extent.x > w - 10 * scale) {
        px = std::max(px * 0.72f, px * (w - 10 * scale) / extent.x);
        extent = font->CalcTextSizeA(px, FLT_MAX, 0, title);
    }
    ImVec2 tp{p0.x + std::max(5 * scale, (w - extent.x) * 0.5f), p0.y + (h - extent.y) * 0.5f};
    draw->PushClipRect(p0, p1, true);
    draw->AddText(font, px, {tp.x + 1, tp.y + 1}, kShadow, title);
    draw->AddText(font, px, tp, IM_COL32_WHITE, title);
    draw->PopClipRect();
    if (tooltip && *tooltip && ImGui::IsMouseHoveringRect(p0, p1)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.f);
        ImGui::TextUnformatted(tooltip);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void Screen::option_section(const char* title) const {
    const float h = 18 * scale;
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddText(font, 11.f * scale, {p.x + 4 * scale, p.y + 2 * scale}, kCyan, title);
    float line_y = p.y + h - 2 * scale;
    draw->AddLine({p.x, line_y}, {p.x + w, line_y}, IM_COL32(72, 180, 232, 140));
    ImGui::Dummy({w, h + 2 * scale});
}

int Screen::option_stepper(const char* id, const char* title, const std::string& value, bool enabled,
                           const char* tooltip) {
    const float row_h = 24 * scale;
    const float label_w = 200 * scale;
    const float gap = 22 * scale;
    const float btn_w = 60 * scale;
    const float btn_h = 20 * scale;
    const float val_w = 136 * scale;
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float total_w = ImGui::GetContentRegionAvail().x;

    // Subtle row bar behind the right side, matching the original Options rows.
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled({p.x + label_w + 6 * scale, p.y}, {p.x + total_w, p.y + row_h},
                        IM_COL32(8, 68, 120, 90));
    option_row_label(title, p.x, p.y, label_w, row_h, tooltip);

    ImGui::PushID(id);
    ImGui::BeginDisabled(!enabled);
    int delta = 0;
    const float left_x = p.x + label_w + gap;
    const float btn_y = p.y + (row_h - btn_h) * 0.5f;
    const float right_x = left_x + btn_w + val_w;

    auto draw_arrow = [&](const char* bid, const char* art, float bx) {
        ImGui::SetCursorScreenPos({bx, btn_y});
        bool hit = ImGui::InvisibleButton(bid, {btn_w, btn_h}, ImGuiButtonFlags_EnableNav);
        bool over = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        const char* suf = !enabled ? "_on" : ImGui::IsItemActive() ? "_cl" : over ? "_ov" : "_on";
        // Map screen coords back to 1024x768 layout coords for Screen::image.
        float lx = (bx - origin.x) / scale;
        float ly = (btn_y - origin.y) / scale;
        image(std::string(art) + suf, lx, ly, btn_w / scale, btn_h / scale);
        return hit;
    };
    if (draw_arrow("##L", "MainMenu/Options/btn_left", left_x))
        delta = -1;
    if (draw_arrow("##R", "MainMenu/Options/btn_right", right_x))
        delta = 1;

    // Value text centered between the two arrow buttons.
    float px = 11.5f * scale;
    auto extent = font->CalcTextSizeA(px, FLT_MAX, 0, value.c_str());
    if (extent.x > val_w - 6 * scale) {
        px = std::max(px * 0.72f, px * (val_w - 6 * scale) / extent.x);
        extent = font->CalcTextSizeA(px, FLT_MAX, 0, value.c_str());
    }
    ImVec2 vp{left_x + btn_w + (val_w - extent.x) * 0.5f, p.y + (row_h - extent.y) * 0.5f};
    draw->AddText(font, px, {vp.x + 1, vp.y + 1}, kShadow, value.c_str());
    draw->AddText(font, px, vp, enabled ? IM_COL32_WHITE : kDim, value.c_str());

    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::SetCursorScreenPos({p.x, p.y + row_h + 3 * scale});
    ImGui::Dummy({0, 0});
    return delta;
}

bool Screen::option_slider(const char* id, const char* title, float& value, float lo, float hi,
                           const char* fmt, bool enabled, const char* tooltip) {
    const float row_h = 24 * scale;
    const float label_w = 200 * scale;
    const float gap = 22 * scale;
    const float slider_w = 206 * scale;
    const float val_w = 46 * scale;
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float total_w = ImGui::GetContentRegionAvail().x;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled({p.x + label_w + 6 * scale, p.y}, {p.x + total_w, p.y + row_h},
                        IM_COL32(8, 68, 120, 90));
    option_row_label(title, p.x, p.y, label_w, row_h, tooltip);

    ImGui::PushID(id);
    ImGui::BeginDisabled(!enabled);
    ImGui::SetCursorScreenPos({p.x + label_w + gap, p.y + 3 * scale});
    ImGui::SetNextItemWidth(slider_w);
    bool changed = ImGui::SliderFloat("##s", &value, lo, hi, "", ImGuiSliderFlags_AlwaysClamp);
    char buf[32]{};
    std::snprintf(buf, sizeof buf, fmt, value);
    float px = 11.f * scale;
    auto ext = font->CalcTextSizeA(px, FLT_MAX, 0, buf);
    ImVec2 vp{p.x + label_w + gap + slider_w + val_w - ext.x, p.y + (row_h - ext.y) * 0.5f};
    draw->AddText(font, px, {vp.x + 1, vp.y + 1}, kShadow, buf);
    draw->AddText(font, px, vp, enabled ? IM_COL32_WHITE : kDim, buf);
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::SetCursorScreenPos({p.x, p.y + row_h + 3 * scale});
    ImGui::Dummy({0, 0});
    return changed;
}

bool Screen::option_int_slider(const char* id, const char* title, int& value, int lo, int hi, bool enabled,
                               const char* tooltip) {
    const float row_h = 24 * scale;
    const float label_w = 200 * scale;
    const float gap = 22 * scale;
    const float slider_w = 206 * scale;
    const float val_w = 46 * scale;
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float total_w = ImGui::GetContentRegionAvail().x;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled({p.x + label_w + 6 * scale, p.y}, {p.x + total_w, p.y + row_h},
                        IM_COL32(8, 68, 120, 90));
    option_row_label(title, p.x, p.y, label_w, row_h, tooltip);

    ImGui::PushID(id);
    ImGui::BeginDisabled(!enabled);
    ImGui::SetCursorScreenPos({p.x + label_w + gap, p.y + 3 * scale});
    ImGui::SetNextItemWidth(slider_w);
    bool changed = ImGui::SliderInt("##si", &value, lo, hi, "", ImGuiSliderFlags_AlwaysClamp);
    auto txt = std::to_string(value);
    float px = 11.f * scale;
    auto ext = font->CalcTextSizeA(px, FLT_MAX, 0, txt.c_str());
    ImVec2 vp{p.x + label_w + gap + slider_w + val_w - ext.x, p.y + (row_h - ext.y) * 0.5f};
    draw->AddText(font, px, {vp.x + 1, vp.y + 1}, kShadow, txt.c_str());
    draw->AddText(font, px, vp, enabled ? IM_COL32_WHITE : kDim, txt.c_str());
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::SetCursorScreenPos({p.x, p.y + row_h + 3 * scale});
    ImGui::Dummy({0, 0});
    return changed;
}

bool Screen::option_text(const char* id, const char* title, std::string& text, const char* hint,
                         std::size_t max, bool enabled, const char* tooltip) {
    const float row_h = 24 * scale;
    const float label_w = 200 * scale;
    const float gap = 22 * scale;
    const float field_w = 256 * scale;
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float total_w = ImGui::GetContentRegionAvail().x;
    ImGui::GetWindowDrawList()->AddRectFilled({p.x + label_w + 6 * scale, p.y}, {p.x + total_w, p.y + row_h},
                                              IM_COL32(8, 68, 120, 90));
    option_row_label(title, p.x, p.y, label_w, row_h, tooltip);

    ImGui::PushID(id);
    ImGui::BeginDisabled(!enabled);
    ImGui::SetCursorScreenPos({p.x + label_w + gap, p.y + 2 * scale});
    ImGui::SetNextItemWidth(field_w);
    bool changed = input("##t", text, hint, max);
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::SetCursorScreenPos({p.x, p.y + row_h + 3 * scale});
    ImGui::Dummy({0, 0});
    return changed;
}

void Menu::previous() {
    if (pending) {
        pending.reset();
        if (!listing)
            return;
    }
    if (!game.message.empty()) {
        game.message.clear();
        return;
    }
    switch (game.page) {
    case Page::Debriefing:
    case Page::Briefing:
        game.page = Page::Campaign;
        break;
    case Page::Home:
        game.page = Page::Quit;
        break;
    case Page::Host:
    case Page::Direct:
        join_mode = Joining::Lan;
        password.clear();
        address.clear();
        pin.clear();
        game.page = Page::Network;
        break;
    case Page::Setup:
        game.quit = true;
        break;
    default:
        game.page = Page::Home;
    }
}

void Menu::main_page() {
    image("MainMenu/mm_background");
    label("Main Menu", 192, 190, 640, 30, 16.f, kCyan, 0);
    struct Choice {
        const char* id;
        const char* art;
        const char* title;
        const char* help;
        Page page;
    };
    static constexpr Choice choices[] = {
        {"startgame", "campaign", "Campaign", "Choose a mission and take command of the rescue operation.",
         Page::Campaign},
        {"freeplay", "freeplay", "Free Play",
         "Free Play: Watch over your city! Face a wide variety of events in Endless Game and the Challenge!",
         Page::Freeplay},
        {"multiplayer", "multiplayer", "Multiplayer",
         "Play on the LAN or internet, browse public games or use a join code.", Page::Network},
        {"mods", "modifications", "Modifications", "Choose which installed modification to play.",
         Page::Mods},
        {"options", "options", "Options", "Adjust game, graphics, sound and modification settings.",
         Page::Settings},
        {"savegames", "loadsave", "Saved Games", "Loading saved games is not available yet.", Page::Home},
        {"credits", "credits", "Credits", "View the credits.", Page::Credits},
        {"quit", "exitgame", "Quit", "Close OpenEmery and return to the desktop.", Page::Quit}};
    std::string help;
    for (const auto& item : choices) {
        auto* e = game.home.root.child(item.id);
        if (!e)
            continue;
        auto x = static_cast<float>(e->x.value_or(0));
        auto y = static_cast<float>(e->y.value_or(0));
        if (main_button(std::string("MainMenu/mm_btn_") + item.art, item.title, x, y,
                        item.page != Page::Home, x >= 512)) {
            game.page = item.page;
            game.message.clear();
            if (item.page == Page::Settings) {
                draft = game.prefs;
                tab = 0;
            }
            if (item.page == Page::Network) {
                join_mode = Joining::Lan;
                hosting_mode = Hosting::Lan;
                password.clear();
                code.clear();
                pin.clear();
                for (std::size_t i = 0; i < game.maps.size(); ++i) {
                    auto k = vfs::fold_case(game.maps[i]);
                    if (k.starts_with("maps/multiplayer.")) {
                        network_map = i;
                        break;
                    }
                    if (k.starts_with("maps/freeplay."))
                        network_map = i;
                }
                refresh();
            }
            if (item.page == Page::Mods)
                chosen = game.active;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) ||
            (ImGui::GetIO().NavVisible && ImGui::IsItemFocused()))
            help = item.help;
    }
    if (!help.empty()) {
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(point(430, 260), point(584, 464), true);
        draw->AddText(font, 12.f * scale, point(434, 266), IM_COL32(235, 245, 255, 235), help.c_str(),
                      nullptr, 146 * scale);
        draw->PopClipRect();
    }
    std::string footer = "OpenEmery";
    if (game.active != 0)
        footer += "  -  " + game.mods[game.active].info.name;
    label(footer, 234, 502, 557, 30, 12.f, kBlue, 0);
}

void Menu::install_mod(const std::string& archive) {
    const fs::path folder = Game::user_mods_folder();
    if (folder.empty()) {
        install_note = "There is no folder to install mods into.";
        return;
    }
    install_note.clear();
    installing = std::async(std::launch::async, [file = path_of(archive), folder] {
        return codec::legacy::install_e4mod(file, folder);
    });
}

void Menu::finish_install() {
    if (!installing.valid() || installing.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    const auto done = installing.get();
    if (!done) {
        install_note = "Not installed: " + done.error().message;
        return;
    }
    chosen = game.add_mod(done->folder);
    install_note = done->previous.empty() ? "Installed " + done->mod_name + "."
                                          : "Updated " + done->mod_name + "; the old copy is kept.";
}

// The last row of the mod list: it looks like a mod and installs one.
void Menu::install_row() {
    const bool busy = installing.valid();
    const float row_h = 54 * scale;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::BeginDisabled(busy);
    const bool clicked = ImGui::InvisibleButton("##installrow", {width, row_h});
    const bool over = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    auto* draw = ImGui::GetWindowDrawList();
    if (over || busy)
        draw->AddRectFilled(p, {p.x + width, p.y + row_h - 2 * scale}, IM_COL32(7, 68, 115, 150));
    // The icon: a plus where a mod has its picture.
    const ImVec2 a{p.x + 26 * scale, p.y + 4 * scale}, b{a.x + 46 * scale, a.y + 46 * scale};
    const ImVec2 mid{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
    draw->AddRect(a, b, kBlue, 3 * scale, 0, 1.5f * scale);
    draw->AddLine({mid.x - 11 * scale, mid.y}, {mid.x + 11 * scale, mid.y}, kBlue, 3 * scale);
    draw->AddLine({mid.x, mid.y - 11 * scale}, {mid.x, mid.y + 11 * scale}, kBlue, 3 * scale);
    std::string title = "Install mod (.e4mod)...";
    if (busy)
        title = "Installing" + std::string(1 + static_cast<std::size_t>(ImGui::GetTime() * 2) % 3, '.');
    const float px = 12.f * scale;
    const auto extent = font->CalcTextSizeA(px, FLT_MAX, 0, title.c_str());
    const ImVec2 at_text{p.x + 84 * scale, p.y + (row_h - extent.y) * 0.5f};
    draw->AddText(font, px, {at_text.x + 1, at_text.y + 1}, kShadow, title.c_str());
    draw->AddText(font, px, at_text, kBlue, title.c_str());
    if (clicked)
        gpu.choose_file({}, "Emergency 4 mod", "e4mod");
}

void Menu::run() {
    style();
    Background background(*this);
    // Pick a sensible default multiplayer map even when jumping straight to Host/Direct via --page.
    for (std::size_t i = 0; i < game.maps.size(); ++i) {
        auto k = vfs::fold_case(game.maps[i]);
        if (k.starts_with("maps/multiplayer.")) {
            network_map = i;
            break;
        }
        if (k.starts_with("maps/freeplay."))
            network_map = i;
    }
    if (game.page == Page::Direct)
        join_mode = Joining::Direct;
    mission = game.operation;
    const auto report_panel = [&](const char* title) {
        panel("MainMenu/Campaign/background", title);
        ImGui::GetWindowDrawList()->AddRectFilledMultiColor(
            point(kReportLeft, kReportTop), point(kReportRight, kReportBottom), kReportTopLeft,
            kReportTopRight, kReportBottomRight, kReportBottomLeft);
    };
    const auto paragraph = [](std::string text) {
        for (std::size_t pos = 0; (pos = text.find(R"(\n)", pos)) != std::string::npos; ++pos)
            text.replace(pos, 2, 1, '\n');
        ImGui::TextWrapped("%s", text.c_str());
    };
    std::optional<model::UnitCatalog> deployment;
    std::vector<const model::UnitEntry*> deployment_choices; // into *deployment
    bool scroll_to_mission = true;
    bool playing_film = false;
    int shot_frame = 0;
    while (!game.quit && game.launch.empty()) {
        drivers::InputFrame frame;
        gpu.poll_input(frame);
        if (frame.quit) {
            game.quit = true;
            break;
        }
        if (auto folder = gpu.take_chosen_folder()) {
            if (game.page == Page::Setup) {
                game.discover(path_of(*folder));
                if (game.page == Page::Home)
                    game.save_preferences();
            } else if (game.page == Page::Mods) {
                // The answer of either dialog: a folder to add, or an archive to install.
                const fs::path answer = path_of(*folder);
                std::error_code ec;
                if (fs::is_regular_file(answer, ec) && vfs::fold_case(utf8(answer.extension())) == ".e4mod") {
                    if (!installing.valid())
                        install_mod(*folder);
                } else {
                    chosen = game.add_mod(answer);
                }
            }
        }
        finish_install();
        if (game.show_loading) {
            loading("Endless Game");
            auto pic = gpu.ui_to_image();
            if (pic && shot_frame >= 1) {
                if (auto png = codec::image::write_png(*pic)) {
                    std::ofstream out(path_of(game.screenshot), std::ios::binary);
                    out.write(reinterpret_cast<const char*>(png->data()),
                              static_cast<std::streamsize>(png->size()));
                }
                game.quit = true;
                break;
            }
            ++shot_frame;
            continue;
        }
        begin();
        if (playing_film) {
            playing_film = !background.film(game.missions[mission].briefing_video);
            end();
            continue;
        }
        if (game.screenshot.empty())
            background.update();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive()) {
            if (deployment) deployment.reset();
            else if (!installing.valid()) previous();
        }
        switch (game.page) {
        case Page::Setup:
            label("OpenEmery", 200, 238, 624, 64, 38);
            label("Select your Emergency 4 or 911: First Responders installation.", 150, 310, 724, 46, 16,
                  kBlue);
            at(233, 374, 558);
            input("##folder", folder_path, "Installation path");
            if (pda_button("Choose game folder", 233, 428, 263, 38))
                gpu.choose_folder(folder_path);
            if (pda_button("Open", 528, 428, 263, 38, !folder_path.empty())) {
                game.discover(path_of(folder_path));
                if (game.page == Page::Home)
                    game.save_preferences();
            }
            break;
        case Page::Home:
            main_page();
            break;
        case Page::Mods: {
            panel("MainMenu/Mods/background", "Modifications");
            if (pda_button("Add folder...", 662, 193, 114, 22))
                gpu.choose_folder(utf8(game.base.parent_path()));
            bool activate = false;
            at(246, 282);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
            ImGui::BeginChild("mods", {536 * scale, 114 * scale});
            for (std::size_t i = 0; i < game.mods.size(); ++i) {
                const auto& entry = game.mods[i];
                ImGui::PushID(static_cast<int>(i));
                const float row_h = 54 * scale;
                ImVec2 p = ImGui::GetCursorScreenPos();
                const float avail_w = ImGui::GetContentRegionAvail().x;
                bool sel = (i == chosen);
                bool clicked = ImGui::InvisibleButton("##modrow", {avail_w, row_h});
                bool over = ImGui::IsItemHovered();
                if (clicked) {
                    install_note.clear();
                    chosen = i;
                    activate = ImGui::IsMouseDoubleClicked(0);
                }
                auto* draw = ImGui::GetWindowDrawList();
                if (sel)
                    draw->AddRectFilled(p, {p.x + avail_w, p.y + row_h - 2 * scale},
                                        IM_COL32(11, 115, 190, 200));
                else if (over)
                    draw->AddRectFilled(p, {p.x + avail_w, p.y + row_h - 2 * scale},
                                        IM_COL32(7, 68, 115, 150));
                // Draw mod icon inside the list row (matches modsmenu.xml).
                float icon_lx = (p.x + 26 * scale - origin.x) / scale;
                float icon_ly = (p.y + 4 * scale - origin.y) / scale;
                if (entry.icon.empty())
                    image(i ? "MainMenu/mm_icon_moddefault" : "MainMenu/mm_icon_modoriginal", icon_lx,
                          icon_ly, 46, 46);
                else
                    image(utf8(entry.path), icon_lx, icon_ly, 46, 46, &entry.icon);
                float px = 12.f * scale;
                auto extent = font->CalcTextSizeA(px, FLT_MAX, 0, entry.info.name.c_str());
                ImVec2 tp{p.x + 84 * scale, p.y + (row_h - extent.y) * 0.5f};
                draw->AddText(font, px, {tp.x + 1, tp.y + 1}, kShadow, entry.info.name.c_str());
                draw->AddText(font, px, tp, IM_COL32_WHITE, entry.info.name.c_str());
                ImGui::PopID();
            }
            install_row();
            ImGui::EndChild();
            ImGui::PopStyleVar();
            const auto& m = game.mods[chosen];
            std::string author = m.info.author.empty() ? m.info.name : ("Author: " + m.info.author);
            label(author, 248, 404, 526, 20, 12.f, IM_COL32_WHITE, -1);
            at(248, 424);
            ImGui::BeginChild("description", {526 * scale, 52 * scale});
            ImGui::TextWrapped("%s", (install_note.empty() ? m.info.info : install_note).c_str());
            ImGui::EndChild();
            // Leaving waits for the files to be in place.
            const bool may_leave = !installing.valid();
            if (ok("OK", may_leave) || (activate && may_leave)) {
                // Finish drawing before replacing the mounted files used by the video worker.
                end();
                game.loading_map.clear();
                loading(m.info.name);
                background.stop_video();
                if (game.mount(chosen))
                    return;
                continue;
            }
            if (back() && may_leave)
                previous();
            break;
        }
        case Page::Campaign: {
            panel("MainMenu/Campaign/background", "Campaign");
            label("Nr.", 235, 286, 145, 22, 12.f, IM_COL32_WHITE, 0);
            label("Description", 395, 286, 240, 22, 12.f, IM_COL32_WHITE, 0);
            label("Budget", 645, 286, 130, 22, 12.f, IM_COL32_WHITE, 0);
            bool start = false;
            if (game.missions.empty()) {
                label("No installed missions found", 250, 340, 520, 40, 13.f);
            } else {
                at(248, 315);
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
                ImGui::BeginChild("missions", {530 * scale, 128 * scale});
                for (std::size_t i = 0; i < game.missions.size(); ++i) {
                    const auto& m = game.missions[i];
                    ImGui::PushID(static_cast<int>(i));
                    const float row_h = 25 * scale;
                    ImVec2 p = ImGui::GetCursorScreenPos();
                    const float avail_w = ImGui::GetContentRegionAvail().x;
                    bool sel = (i == mission);
                    bool clicked = ImGui::InvisibleButton("##mrow", {avail_w, row_h});
                    if (sel && scroll_to_mission) {
                        ImGui::SetScrollHereY(0.5f);
                        scroll_to_mission = false;
                    }
                    bool over = ImGui::IsItemHovered();
                    if (clicked) {
                        mission = i;
                        start = ImGui::IsMouseDoubleClicked(0);
                    }
                    auto* draw = ImGui::GetWindowDrawList();
                    if (sel)
                        draw->AddRectFilled(p, {p.x + avail_w, p.y + row_h - 2 * scale},
                                            IM_COL32(7, 68, 115, 210));
                    else if (over)
                        draw->AddRectFilled(p, {p.x + avail_w, p.y + row_h - 2 * scale},
                                            IM_COL32(7, 68, 115, 110));
                    auto draw_col = [&](const std::string& txt, float cx, float cw, int al) {
                        float px = 11.5f * scale;
                        auto ext = font->CalcTextSizeA(px, FLT_MAX, 0, txt.c_str());
                        if (ext.x > cw - 4 * scale) {
                            px = std::max(px * 0.72f, px * (cw - 4 * scale) / ext.x);
                            ext = font->CalcTextSizeA(px, FLT_MAX, 0, txt.c_str());
                        }
                        ImVec2 tp{cx + (al == 0 ? std::max(0.f, (cw - ext.x) * 0.5f) : 4 * scale),
                                  p.y + (row_h - ext.y) * 0.5f};
                        draw->PushClipRect({cx, p.y}, {cx + cw, p.y + row_h}, true);
                        draw->AddText(font, px, {tp.x + 1, tp.y + 1}, kShadow, txt.c_str());
                        draw->AddText(font, px, tp, IM_COL32_WHITE, txt.c_str());
                        draw->PopClipRect();
                    };
                    std::string number = std::to_string(m.index);
                    if (const auto score = game.best_scores.find(m.name);
                        !game.active && score != game.best_scores.end())
                        number += "   (" + std::to_string(score->second) + "%)";
                    draw_col(number, p.x, 130 * scale, 0);
                    draw_col(game.strings.text(m.name), p.x + 140 * scale, 250 * scale, -1);
                    draw_col(std::to_string(m.dispatch_budget()), p.x + 395 * scale, 120 * scale, 0);
                    ImGui::PopID();
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
            }
            if (ok("Briefing", !game.missions.empty()) || start) {
                game.page = Page::Briefing;
                playing_film = !game.missions[mission].briefing_video.empty();
            }
            if (back())
                previous();
            break;
        }
        case Page::Briefing: {
            const auto& m = game.missions[mission];
            if (deployment) {
                report_panel("Deployment");
                std::int64_t left = m.dispatch_budget();
                for (const auto& item : game.deployment) left -= item.cost;
                label("Choose vehicles with their standard crews", 250, 262, 524, 30, 15, kCyan);
                at(250, 298);
                ImGui::BeginChild("dispatch", {524 * scale, 140 * scale});
                for (const auto* choice : deployment_choices) {
                    const auto& u = *choice;
                    const auto crew = deployment->default_crew(u);
                    const auto price = deployment->deployment_cost(u, crew);
                    const auto selected = [&](const auto& item) {
                        return item.unit == u.id && item.service == u.service;
                    };
                    const auto count = std::count_if(game.deployment.begin(), game.deployment.end(), selected);
                    ImGui::PushID(&u);
                    ImGui::BeginDisabled(count == 0);
                    if (ImGui::SmallButton("-") && count)
                        game.deployment.erase(std::find_if(game.deployment.begin(), game.deployment.end(), selected));
                    ImGui::EndDisabled();
                    ImGui::SameLine(32 * scale);
                    ImGui::Text("%d", static_cast<int>(count));
                    ImGui::SameLine(64 * scale);
                    ImGui::BeginDisabled(price < 0 || price > left ||
                                         game.deployment.size() >= kMaxDeployment);
                    if (ImGui::SmallButton("+"))
                        game.deployment.push_back({u.id, u.service, static_cast<std::int32_t>(price)});
                    ImGui::EndDisabled();
                    ImGui::SameLine(102 * scale);
                    ImGui::Text("%lld", static_cast<long long>(price));
                    ImGui::SameLine(175 * scale);
                    const auto* name = game.strings.find("ID_NAME_" + u.id);
                    ImGui::TextUnformatted(name ? name->c_str() : u.id.c_str());
                    if (ImGui::IsItemHovered() && !crew.empty()) {
                        ImGui::BeginTooltip();
                        for (const auto& member : crew) {
                            const auto* title = game.strings.find("ID_NAME_" + member);
                            ImGui::TextUnformatted(title ? title->c_str() : member.c_str());
                        }
                        ImGui::EndTooltip();
                    }
                    ImGui::PopID();
                }
                ImGui::EndChild();
                label("Remaining  " + std::to_string(left), 250, 449, 220, 25, 13, kGold, -1);
                label("You can dispatch more vehicles on site.", 467, 449, 305, 25, 12, kBlue, 1);
                if (ok("Deploy")) {
                    game.operation = mission;
                    game.play(m.map);
                }
                if (back()) deployment.reset();
                break;
            }
            report_panel("Briefing");
            label(game.strings.text(m.name), 245, 274, 530, 30, 15, kCyan);
            at(250, 312);
            ImGui::BeginChild("briefing", {524 * scale, 128 * scale});
            // The game's briefing texts: ID_01, ID_02, ...
            char id[16];
            std::snprintf(id, sizeof id, "ID_%02d", m.index);
            if (const auto* body = game.strings.find(id))
                paragraph(*body);
            ImGui::EndChild();
            label("Budget  " + std::to_string(m.dispatch_budget()), 250, 449, 220, 25, 13, kGold, -1);
            if (!m.briefing_video.empty() && pda_button("Replay film", 630, 448, 142, 25))
                playing_film = true;
            if (ok(m.deployment_budget > 0 ? "Plan" : "Start")) {
                game.deployment.clear();
                if (m.deployment_budget > 0) {
                    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
                        auto bytes = game.files.read(path);
                        if (!bytes) return std::nullopt;
                        return std::move(*bytes);
                    };
                    deployment = codec::legacy::load_unit_catalog(game.files.list(), read, nullptr, m.index);
                    deployment_choices = deployable(*deployment, read);
                } else {
                    game.operation = mission;
                    game.play(m.map);
                }
            }
            if (back())
                previous();
            break;
        }
        case Page::Debriefing: {
            const auto& m = game.missions[mission];
            const auto& report = game.report;
            const auto& status = report.status;
            const bool won = status.result == sim::MissionResult::Succeeded;
            report_panel("Results");
            label(game.strings.text(m.name), 245, 270, 530, 30, 15, kCyan);
            std::string verdict = won ? "Mission accomplished" : "Mission failed";
            if (won) {
                const auto percent = std::lround(std::clamp(status.rating, 0.f, 1.f) * 100.f);
                verdict += "    " + std::to_string(percent) + "% efficiency";
            }
            label(verdict, 245, 300, 530, 24, 14, kGold);
            at(250, 330);
            ImGui::BeginChild("report", {524 * scale, 112 * scale});
            for (const auto& text : {status.fail_reason, status.comment}) {
                if (!text.empty())
                    paragraph(game.strings.text(text));
            }
            for (const auto& goal : report.objectives) {
                const char* state = goal.failed ? "Failed" : goal.accomplished ? "Done" : "Open";
                paragraph(std::string(state) + "   " + game.strings.text(goal.key));
            }
            ImGui::EndChild();
            label("Funds left  " + std::to_string(report.funds), 250, 449, 220, 25, 13, kGold, -1);
            const bool next = won && !m.tutorial && !m.finale && mission + 1 < game.missions.size() &&
                              !game.missions[mission + 1].tutorial;
            if (next && ok("Next mission")) {
                ++mission;
                game.page = Page::Briefing;
                playing_film = !game.missions[mission].briefing_video.empty();
            }
            if (pda_button(won ? "Replay" : "Retry", 445, 501, 136, 28))
                game.page = Page::Briefing;
            if (back("Missions"))
                previous();
            break;
        }
        case Page::Freeplay: {
            image("MainMenu/Freeplay/background");
            for (int i = 0; i < 2; ++i) {
                float x = i ? 513.f : 385.f;
                bool selected = challenge == (i != 0);
                if (sprite_button(i ? "##fp_chal" : "##fp_endless",
                                  std::string("MainMenu/Freeplay/selector_") +
                                      (i ? "challenge" : "neverending"),
                                  x, 186, 132, 45, true, selected))
                    challenge = i != 0;
                bool over = ImGui::IsItemHovered();
                label(i ? "Challenge" : "Endless Game", x, 189, 132, 20, 12.f,
                      (selected || over) ? IM_COL32_WHITE : IM_COL32(220, 236, 250, 215), 0);
            }
            at(252, 300);
            ImGui::BeginChild("rules", {520 * scale, 118 * scale});
            ImGui::TextWrapped(
                "%s",
                game.strings.text(challenge ? "ID_FREEPLAY_CHALLENGE_DESC" : "ID_FREEPLAY_NEVERENDING_DESC")
                    .c_str());
            ImGui::EndChild();
            if (!game.freeplay.empty()) {
                label("Map", 252, 434, 62, 20, 12.f, kBlue, 1);
                if (game.freeplay.size() > 1) {
                    if (sprite_button("##fp_map_l", "MainMenu/Options/btn_left", 326, 434, 65, 20))
                        map = (map + game.freeplay.size() - 1) % game.freeplay.size();
                    label(game.freeplay[map], 396, 434, 300, 20, 12.f, IM_COL32_WHITE, 0);
                    if (sprite_button("##fp_map_r", "MainMenu/Options/btn_right", 701, 434, 65, 20))
                        map = (map + 1) % game.freeplay.size();
                } else {
                    label(game.freeplay[map], 326, 434, 440, 20, 12.f, IM_COL32_WHITE, -1);
                }
            } else {
                label("No free play maps found", 250, 434, 520, 24, 12.5f);
            }
            if (ok("OK", !game.freeplay.empty())) {
                std::vector<std::string> extra;
                if (challenge)
                    extra.push_back("--challenge");
                game.play(game.freeplay[map], extra);
            }
            if (back())
                previous();
            break;
        }
        case Page::Credits:
            panel("MainMenu/Credits/background", "Credits");
            at(248, 304);
            ImGui::BeginChild("names", {530 * scale, 174 * scale});
            ImGui::TextUnformatted("OpenEmery contributors");
            ImGui::Spacing();
            ImGui::TextUnformatted(game.credits.c_str());
            ImGui::EndChild();
            if (back())
                previous();
            break;
        case Page::Quit:
            image("MainMenu/background_notice");
            label("Do you really want to quit?", 244, 304, 534, 174, 14.f);
            if (ok("OK"))
                game.quit = true;
            if (back("Cancel"))
                previous();
            break;
        case Page::Settings:
            settings();
            break;
        default:
            network();
        }
        end();
        if (!game.screenshot.empty()) {
            auto pic = gpu.ui_to_image();
            if (!pic) {
                std::fprintf(stderr, "%s\n", pic.error().message.c_str());
                return;
            }
            if (++shot_frame >= 2) {
                if (auto png = codec::image::write_png(*pic)) {
                    std::ofstream out(path_of(game.screenshot), std::ios::binary);
                    out.write(reinterpret_cast<const char*>(png->data()),
                              static_cast<std::streamsize>(png->size()));
                }
                game.quit = true;
                break;
            }
            continue;
        }
        if (!game.launch.empty()) {
            std::string title = game.loading_map;
            if (game.page == Page::Briefing)
                title = game.strings.text(game.missions[mission].name);
            if (game.page == Page::Freeplay)
                title = challenge ? "Challenge" : "Endless Game";
            if (game.page == Page::Network || game.page == Page::Direct || game.page == Page::Host)
                title = "Multiplayer";
            loading(title);
        }
    }
}
} // namespace oe::game
