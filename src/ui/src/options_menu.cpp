#include "oe/ui/options_menu.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <utility>

namespace oe::ui {
namespace {

// Where the original puts its rows: the texts, and the arrow buttons beside them. The first
// row chooses the mod.
constexpr std::array<int, kOptionsRows + 1> kTextY{268, 296, 326, 355, 385, 415, 443};
constexpr std::array<int, kOptionsRows + 1> kButtonY{266, 295, 324, 353, 383, 412, 441};
constexpr int kHelpY = 468;

std::string row_id(int row, const char* what) {
    return "modRow" + std::to_string(row) + what;
}

void set_look_text(model::UiElement& e, const std::string& text) {
    e.look.text = text;
    for (std::optional<model::UiLook>& state : e.states) {
        if (state && state->text) {
            state->text = text;
        }
    }
}

// The original with our section added; an empty optional if a piece is missing.
std::optional<model::UiDialog> with_mod_section(model::UiDialog dialog) {
    const model::UiElement* game = dialog.root.child("boxGameOptions");
    const model::UiElement* tab = dialog.root.child("btnSelectGameOptions");
    if (!game || !tab) {
        return std::nullopt;
    }
    const model::UiElement* title = game->child("textTooltipsTitle");
    const model::UiElement* value = game->child("textTooltips");
    const model::UiElement* left = game->child("btnTooltipsLeft");
    const model::UiElement* right = game->child("btnTooltipsRight");
    const model::UiElement* background = game->child("bmpPdaBackground");
    if (!title || !value || !left || !right || !background) {
        return std::nullopt;
    }
    model::UiElement box = *game;
    box.id = "boxModOptions";
    box.children.clear();
    const auto piece = [&box](const model::UiElement& from, std::string id, int y) -> model::UiElement& {
        model::UiElement e = from;
        e.id = std::move(id);
        e.y = y;
        e.children.clear();
        box.children.push_back(std::move(e));
        return box.children.back();
    };
    for (int row = 0; row <= kOptionsRows; ++row) {
        const auto r = static_cast<std::size_t>(row);
        set_look_text(piece(*title, row_id(row, "title"), kTextY[r]), "");
        set_look_text(piece(*value, row_id(row, "value"), kTextY[r]), "");
        piece(*left, row_id(row, "left"), kButtonY[r]);
        piece(*right, row_id(row, "right"), kButtonY[r]);
    }
    {
        model::UiElement& help = piece(*title, "modHelp", kHelpY);
        help.width = 505;
        help.height = 32;
        help.look.halign = model::UiHAlign::Center;
        help.look.single_line = false;
        set_look_text(help, "");
    }
    box.children.push_back(*background); // behind the rows
    model::UiElement mods = *tab;
    mods.id = "btnSelectMods";
    set_look_text(mods, "Mods");
    dialog.root.children.insert(dialog.root.children.begin(), std::move(mods));
    dialog.root.children.push_back(std::move(box));
    return dialog;
}

std::string shown(const model::ConfigSetting& s) {
    switch (s.type) {
    case model::ConfigType::Bool:
        return s.value.integer != 0 ? "On" : "Off";
    case model::ConfigType::Int:
        return std::to_string(s.value.integer);
    case model::ConfigType::Float: {
        char text[32];
        std::snprintf(text, sizeof text, "%g", static_cast<double>(std::round(s.value.number * 1000.0f) / 1000.0f));
        return text;
    }
    case model::ConfigType::Choice: {
        const auto i = static_cast<std::size_t>(std::max(s.value.integer, 0));
        return i < s.choices.size() ? s.choices[i] : std::string();
    }
    case model::ConfigType::String:
        return s.value.text;
    }
    return {};
}

} // namespace

OptionsMenu::OptionsMenu(model::UiDialog original, UiResources& resources) {
    if (auto dialog = with_mod_section(std::move(original))) {
        panel_ = Panel(std::move(*dialog), resources);
    }
    if (panel_.empty()) {
        return;
    }
    for (const char* hidden : {"boxGameOptions", "boxGfxOptions", "boxSoundOptions", "boxMultiplayerOptions",
                               "btnSelectGameOptions", "btnSelectGfxOptions", "btnSelectSoundOptions",
                               "btnSelectMultiplayerOptions"}) {
        panel_.set_visible(panel_.find(hidden), false);
    }
    if (const int tab = panel_.find("btnSelectMods"); tab >= 0) {
        panel_.node(tab).checked = true;
    }
    refresh();
}

void OptionsMenu::set_settings(std::vector<model::ConfigSetting> settings, bool locked) {
    settings_ = std::move(settings);
    locked_ = locked;
    pages_.clear();
    std::vector<std::string> mods; // in the order they appear
    for (const model::ConfigSetting& s : settings_) {
        if (std::find(mods.begin(), mods.end(), s.mod) == mods.end()) {
            mods.push_back(s.mod);
        }
    }
    for (const std::string& mod : mods) {
        const std::size_t first = pages_.size();
        for (std::size_t i = 0; i < settings_.size(); ++i) {
            const model::ConfigSetting& s = settings_[i];
            if (s.mod != mod) {
                continue;
            }
            if (pages_.size() == first || pages_.back().settings.size() >= kOptionsRows) {
                pages_.push_back({s.title.empty() ? s.mod : s.title, {}});
            }
            pages_.back().settings.push_back(i);
        }
        if (pages_.size() - first > 1) {
            for (std::size_t p = first; p < pages_.size(); ++p) {
                pages_[p].title += " " + std::to_string(p - first + 1) + "/" + std::to_string(pages_.size() - first);
            }
        }
    }
    page_ = 0;
    held_node_ = hover_row_ = -1;
    refresh();
}

void OptionsMenu::refresh() {
    if (panel_.empty()) {
        return;
    }
    const Page* page = page_ < pages_.size() ? &pages_[page_] : nullptr;
    std::string help;
    for (int row = 0; row <= kOptionsRows; ++row) {
        std::string title, value;
        bool arrows = false;
        if (row == 0) {
            title = page ? "Mod" : "";
            value = page ? page->title : "";
            arrows = pages_.size() > 1;
        } else if (page && static_cast<std::size_t>(row) <= page->settings.size()) {
            const model::ConfigSetting& s = settings_[page->settings[static_cast<std::size_t>(row - 1)]];
            title = s.label;
            value = shown(s);
            arrows = !locked_ && s.type != model::ConfigType::String;
            if (row == hover_row_) {
                help = s.tooltip;
            }
        }
        panel_.set_text(panel_.find(row_id(row, "title")), title);
        panel_.set_text(panel_.find(row_id(row, "value")), value);
        panel_.set_visible(panel_.find(row_id(row, "left")), arrows);
        panel_.set_visible(panel_.find(row_id(row, "right")), arrows);
    }
    if (help.empty()) {
        help = !page ? "No mod has settings" : (locked_ ? "Locked while a map is loaded" : "");
    }
    panel_.set_text(panel_.find("modHelp"), help);
    panel_.set_visible(panel_.find("btnCancel"), !locked_);
}

void OptionsMenu::change(std::size_t index, int direction) {
    model::ConfigSetting& s = settings_[index];
    switch (s.type) {
    case model::ConfigType::Bool:
        s.value.integer = s.value.integer != 0 ? 0 : 1;
        break;
    case model::ConfigType::Int: {
        const long long next = static_cast<long long>(s.value.integer) +
                               static_cast<long long>(direction) * std::max(s.step_int, 1);
        s.value.integer = static_cast<std::int32_t>(
            std::clamp<long long>(next, s.min_int, std::max(s.min_int, s.max_int)));
        break;
    }
    case model::ConfigType::Float: {
        const float step = s.step_float > 0 ? s.step_float : (s.max_float - s.min_float) / 10.0f;
        s.value.number = std::clamp(s.value.number + static_cast<float>(direction) * step, s.min_float,
                                    std::max(s.min_float, s.max_float));
        break;
    }
    case model::ConfigType::Choice:
        if (const int count = static_cast<int>(s.choices.size()); count > 0) {
            s.value.integer = (s.value.integer + direction + count) % count;
        }
        break;
    case model::ConfigType::String:
        break;
    }
}

UiPlacement OptionsMenu::placement(float screen_w, float screen_h) {
    const float scale = std::max(std::min(screen_w / 1024.0f, screen_h / 768.0f), 0.01f);
    return {(screen_w - 1024.0f * scale) / 2, (screen_h - 768.0f * scale) / 2, scale};
}

OptionsMenu::Result OptionsMenu::update(const HudInput& in, float screen_w, float screen_h) {
    if (panel_.empty()) {
        return Result::None;
    }
    const Panel::Hit hit = panel_.pick(in.mouse_x, in.mouse_y, placement(screen_w, screen_h));
    const std::string& id = panel_.id(hit.node);
    hover_row_ = -1;
    int arrow = 0;
    if (id.size() > 7 && id.starts_with("modRow")) {
        hover_row_ = id[6] - '0';
        const std::string_view what = std::string_view(id).substr(7);
        arrow = what == "left" ? -1 : what == "right" ? 1 : 0;
    }
    panel_.set_hover(hit);
    if (in.left_pressed) {
        held_node_ = hit.node;
    }
    panel_.set_held(held_node_ >= 0 && in.left_down ? Panel::Hit{held_node_, -1, -1} : Panel::Hit{});
    Result result = Result::None;
    if (in.left_released) {
        if (hit.node >= 0 && hit.node == held_node_) {
            if (id == "btnOk") {
                result = Result::Ok;
            } else if (id == "btnCancel") {
                result = Result::Cancel;
            } else if (arrow != 0 && hover_row_ == 0 && !pages_.empty()) {
                page_ = (arrow > 0 ? page_ + 1 : page_ + pages_.size() - 1) % pages_.size();
            } else if (arrow != 0 && !locked_ && page_ < pages_.size() && hover_row_ > 0 &&
                       static_cast<std::size_t>(hover_row_) <= pages_[page_].settings.size()) {
                change(pages_[page_].settings[static_cast<std::size_t>(hover_row_ - 1)], arrow);
            }
        }
        held_node_ = -1;
    }
    refresh();
    return result;
}

void OptionsMenu::draw(render::UiDrawList& list, float screen_w, float screen_h, double time) const {
    if (panel_.empty()) {
        return;
    }
    const UiPlacement at = placement(screen_w, screen_h);
    panel_.draw(list, at, {0, 0, screen_w, screen_h}, time);
}

} // namespace oe::ui
