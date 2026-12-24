// The first tab (Tasks) of the messages panel (basewindow.xml), the big panel left of the
// minimap: the free play's tasks as the original lists them ("07:31 Vehicle on fire!", the
// points once done, STILL OPEN / COMPLETE in the row's colour, `090708`, `090734`), then the
// freeplay calls (OECallout). The rows sit on the lines of the original's objectives list
// (boxObjectives: the text, score and status columns, 20 pixels apart) and use its font; the
// tips' scroll bar (boxTipps) shows when there are more rows than lines, and the wheel
// scrolls them a line at a time.
#include "oe/ui/hud.hpp"

#include "panel_style.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace oe::ui {
namespace {

using render::UiRect;

// The minimap buttons' pictures, smaller (layout pixels).
const char* const kCasualtyIcon = "base:UI/Game/radar/injuries_on.dds";
const char* const kFireIcon = "base:UI/Game/radar/fire_on.dds";
constexpr float kIcon = 16;
constexpr float kCountColumn = 50; // an icon and its count

const std::string kShowOnMap = "Show on map";

UiRect on_screen(const UiPlacement& at, const UiRect& r) {
    return {at.sx(r.x0), at.sy(r.y0), at.sx(r.x1), at.sy(r.y1)};
}

UiRect moved(const UiRect& r, float dx, float dy) {
    return {r.x0 + dx, r.y0 + dy, r.x1 + dx, r.y1 + dy};
}

// "12:05": minutes and seconds.
std::string since(double seconds) {
    const int total = static_cast<int>(std::clamp(seconds, 0.0, 359999.0));
    std::string out = std::to_string(total / 60);
    out += total % 60 < 10 ? ":0" : ":";
    out += std::to_string(total % 60);
    return out;
}

// Two fifths of the way to white: the name under the pointer.
std::uint32_t lighter(std::uint32_t c) {
    std::uint32_t out = c & 0xff000000u;
    for (int shift = 0; shift < 24; shift += 8) {
        const std::uint32_t v = (c >> shift) & 0xffu;
        out |= (v + (255 - v) * 2 / 5) << shift;
    }
    return out;
}

// An element's picture: its normal state's, else its own.
const model::UiLook* picture_look(const model::UiElement& e) {
    const auto& n = e.states[static_cast<std::size_t>(model::UiState::Normal)];
    if (n && n->image) {
        return &*n;
    }
    return e.look.image ? &e.look : nullptr;
}

} // namespace

std::uint32_t task_colour(TaskStatus s) {
    switch (s) {
    case TaskStatus::Open:
        return style::rgba(255, 255, 0); // defRunningColorNormal ffff00
    case TaskStatus::Complete:
        return style::rgba(80, 255, 80); // defSolvedColorNormal 50ff50
    case TaskStatus::Failed:
        break;
    }
    return style::rgba(255, 80, 80); // defFailedColorNormal ff5050
}

std::uint32_t callout_colour(CalloutColour c) {
    switch (c) {
    case CalloutColour::Grey:
        return style::rgba(128, 130, 136);
    case CalloutColour::Orange:
        return style::rgba(236, 148, 38);
    case CalloutColour::Red:
        break;
    }
    return style::rgba(226, 54, 44);
}

void Hud::init_callouts() {
    Panel& base = slot(Part::Basewindow).panel;
    if (base.empty()) {
        return;
    }
    // The game names two tabs in free play, Tasks and Tips (`090708`); the other three stay
    // hidden. The first is picked from the start.
    static const std::string kTasks = "Tasks", kTips = "Tips";
    const auto game = [this](const char* id, const std::string& fallback) {
        const std::string* t = resources_ ? resources_->strings().find(id) : nullptr;
        return t ? *t : fallback;
    };
    base.set_text(ids_.tabs[0], game("ID_STATIC_OBJECTIVES", kTasks));
    base.set_text(ids_.tabs[1], game("ID_STATIC_TIPS", kTips));
    for (std::size_t i = 2; i < ids_.tabs.size(); ++i) {
        base.set_visible(ids_.tabs[i], false);
    }
    for (std::size_t i = 0; i < ids_.tabs.size(); ++i) {
        if (const int n = ids_.tabs[i]; n >= 0) {
            base.node(n).checked = static_cast<int>(i) == message_tab_;
        }
    }
    const int box = base.find("boxObjectives");
    if (box < 0) {
        return;
    }
    CalloutLayout& c = calls_;
    c.box = base.rect(box);
    // The objectives' columns; the base game's offsets where a mod's file lacks them.
    const int text = base.find("boxObjectives/ob_text0");
    const int next = base.find("boxObjectives/ob_text1");
    const int score = base.find("boxObjectives/ob_score0");
    const int status = base.find("boxObjectives/ob_status0");
    c.style = text;
    c.top = text >= 0 ? base.rect(text).y0 : c.box.y0;
    if (text >= 0 && next >= 0 && base.rect(next).y0 > c.top) {
        c.line = base.rect(next).y0 - c.top;
    }
    c.name_x0 = text >= 0 ? base.rect(text).x0 : c.box.x0 + 20;
    c.name_x1 = text >= 0 ? base.rect(text).x1 : c.box.x0 + 350;
    c.time_x0 = score >= 0 ? base.rect(score).x0 : c.box.x0 + 355;
    c.time_x1 = score >= 0 ? base.rect(score).x1 : c.box.x0 + 420;
    c.counts_x0 = status >= 0 ? base.rect(status).x0 : c.box.x0 + 420;
    if (c.top < c.box.y0 || c.top + c.line > c.box.y1) {
        c.box = {}; // no line fits: no list
        return;
    }

    // The tips' scroll bar, moved from its box to ours (the two are the same rectangle in the
    // base game).
    const int tips = base.find("boxTipps");
    const int track = base.find("bmpScrollbar");
    const int lane = base.find("sliderInfo");
    if (tips < 0 || track < 0 || lane < 0) {
        return;
    }
    const model::UiLook* track_look = picture_look(*base.node(track).element);
    const model::UiLook* knob_look = picture_look(*base.node(lane).element);
    if (!track_look || !knob_look) {
        return;
    }
    const float dx = c.box.x0 - base.rect(tips).x0, dy = c.box.y0 - base.rect(tips).y0;
    c.track = moved(base.rect(track), dx, dy).intersect(c.box);
    c.lane = moved(base.rect(lane), dx, dy).intersect(c.box);
    c.track_image = *track_look->image;
    c.knob_image = *knob_look->image;
    c.knob_height = static_cast<float>(std::max(1, knob_look->image_height.value_or(22)));
    if (c.track.empty() || c.lane.empty() || c.lane.height() < c.knob_height) {
        c.track = c.lane = {};
    }
}

bool Hud::callouts_shown() const {
    const Slot& s = slot(Part::Basewindow);
    return !s.panel.empty() && s.shown && !collapsed(Part::Basewindow) && message_tab_ == 0 && !calls_.box.empty();
}

int Hud::callout_lines() const {
    return std::max(1, static_cast<int>((calls_.box.y1 - calls_.top) / calls_.line));
}

int Hud::callouts_listed() const {
    return std::clamp(rows() - first_call_, 0, callout_lines());
}

UiRect Hud::callout_area() const {
    const bool scrolls = rows() > callout_lines() && !calls_.track.empty();
    const float right = scrolls ? calls_.track.x0 : calls_.box.x1;
    return {calls_.box.x0, calls_.top, right, calls_.top + static_cast<float>(callout_lines()) * calls_.line};
}

UiRect Hud::callout_line(int line) const {
    const UiRect a = callout_area();
    const float y = calls_.top + static_cast<float>(line) * calls_.line;
    return {a.x0, y, a.x1, y + calls_.line};
}

UiRect Hud::callout_rect(std::uint32_t id) const {
    if (!callouts_shown()) {
        return {};
    }
    const int tasks = static_cast<int>(tasks_.size());
    for (int line = 0; line < callouts_listed(); ++line) {
        const int row = first_call_ + line;
        if (row >= tasks && callouts_[static_cast<std::size_t>(row - tasks)].id == id) {
            return on_screen(slot(Part::Basewindow).at, callout_line(line));
        }
    }
    return {};
}

UiRect Hud::task_rect(int i) const {
    if (!callouts_shown() || i < 0 || i >= static_cast<int>(tasks_.size())) {
        return {};
    }
    const int line = i - first_call_;
    if (line < 0 || line >= callouts_listed()) {
        return {};
    }
    return on_screen(slot(Part::Basewindow).at, callout_line(line));
}

void Hud::open_message_tab(int tab) {
    message_tab_ = std::clamp(tab, 0, static_cast<int>(ids_.tabs.size()) - 1);
    Panel& base = slot(Part::Basewindow).panel;
    for (std::size_t i = 0; i < ids_.tabs.size(); ++i) {
        if (const int n = ids_.tabs[i]; n >= 0) {
            base.node(n).checked = static_cast<int>(i) == message_tab_;
        }
    }
    set_collapsed(Part::Basewindow, false);
}

void Hud::toggle_callouts() {
    if (!collapsed(Part::Basewindow) && message_tab_ == 0) {
        set_collapsed(Part::Basewindow, true);
    } else {
        open_message_tab(0);
    }
}

void Hud::update_callouts(const HudInput& input, HudEvents& out) {
    hover_call_ = -1;
    const int most = std::max(0, rows() - callout_lines());
    first_call_ = std::clamp(first_call_, 0, most);
    if (!callouts_shown()) {
        held_call_.reset();
        return;
    }
    // Nothing of the HUD lies over the list but its own panel's picture.
    const UiRect area = on_screen(slot(Part::Basewindow).at, callout_area());
    const bool uncovered = hover_part_ == Part::Basewindow || hover_part_ == Part::Count;
    const bool over = uncovered && area.contains(input.mouse_x, input.mouse_y);
    if (over && input.wheel != 0) {
        first_call_ = std::clamp(first_call_ + (input.wheel > 0 ? -1 : 1), 0, most);
    }
    if (over) {
        const int line = static_cast<int>((input.mouse_y - area.y0) / std::max(area.height(), 1.0f) *
                                          static_cast<float>(callout_lines()));
        // A task's row and a call's both answer the pointer: a click looks at the place (as the
        // original's task rows do, play observation 2026-12-18).
        if (line >= 0 && line < callouts_listed()) {
            hover_call_ = line;
        }
    }
    const int tasks = static_cast<int>(tasks_.size());
    std::optional<std::uint32_t> under;
    std::optional<int> under_task;
    if (hover_call_ >= 0) {
        if (const int row = first_call_ + hover_call_; row < tasks) {
            under_task = row;
        } else {
            under = callouts_[static_cast<std::size_t>(row - tasks)].id;
        }
        tooltip_ = &kShowOnMap;
    }
    // A click is a press and a release on the same row.
    if (input.left_pressed) {
        held_call_ = under;
        held_task_ = under_task;
    }
    const bool held = held_call_ || held_task_;
    captures_ = captures_ || (over && !input.left_down && !input.right_down) || (held && input.left_down);
    if (input.left_released) {
        if (held_call_ && held_call_ == under) {
            out.show_callout = *held_call_;
        }
        if (held_task_ && held_task_ == under_task) {
            out.show_task = *held_task_;
        }
        held_call_.reset();
        held_task_.reset();
    } else if (!input.left_down) {
        held_call_.reset(); // the release was missed (focus lost)
        held_task_.reset();
    }
}

void Hud::draw_callouts(render::UiDrawList& list) const {
    const int listed = callouts_shown() ? callouts_listed() : 0;
    if (listed == 0) {
        return;
    }
    const UiPlacement& at = slot(Part::Basewindow).at;
    const UiRect clip = on_screen(at, calls_.box);
    render::UiTextStyle text;
    const bool font = slot(Part::Basewindow).panel.text_style(calls_.style, at.scale, text);
    text.halign = model::UiHAlign::Left;
    text.valign = model::UiVAlign::Center;
    text.single_line = true;
    const auto picture = [&](const std::string& path, const UiRect& r, float v1) {
        if (const UiImage* img = resources_->image(path); img && img->width > 0 && img->height > 0) {
            list.quad(on_screen(at, r), {0, 0, 1, v1}, img->texture, 0xffffffffu, clip);
        }
    };
    for (int line = 0; line < listed; ++line) {
        const auto row = static_cast<std::size_t>(first_call_ + line);
        const UiRect r = callout_line(line);
        if (row < task_texts_.size()) {
            // A task: its time and name, its points once over and its state, all in its colour.
            const TaskText& t = task_texts_[row];
            if (font) {
                render::UiTextStyle look = text;
                look.color = line == hover_call_ ? lighter(t.colour) : t.colour;
                render::draw_text(list, t.label, on_screen(at, {calls_.name_x0, r.y0, calls_.name_x1 - 4, r.y1}),
                                  look, clip);
                render::draw_text(list, t.points, on_screen(at, {calls_.time_x0, r.y0, calls_.time_x1 - 4, r.y1}),
                                  look, clip);
                render::draw_text(list, t.status, on_screen(at, {calls_.counts_x0, r.y0, r.x1, r.y1}), look, clip);
            }
            continue;
        }
        const CalloutRow& c = callouts_[row - task_texts_.size()];
        if (font) {
            render::UiTextStyle name = text;
            name.color = line == hover_call_ ? lighter(callout_colour(c.colour)) : callout_colour(c.colour);
            render::draw_text(list, resources_->strings().text(c.title),
                              on_screen(at, {calls_.name_x0, r.y0, calls_.name_x1 - 4, r.y1}), name, clip);
            render::draw_text(list, since(c.age), on_screen(at, {calls_.time_x0, r.y0, calls_.time_x1 - 4, r.y1}),
                              text, clip);
        }
        // Casualties, then fires, each in its own column so they line up; none for zero.
        float x = calls_.counts_x0;
        for (const auto& [count, icon] : {std::pair{c.casualties, kCasualtyIcon}, std::pair{c.fires, kFireIcon}}) {
            if (count > 0) {
                const float y = r.y0 + (calls_.line - kIcon) / 2;
                picture(icon, {x, y, x + kIcon, y + kIcon}, 1);
                if (font) {
                    render::draw_text(list, std::to_string(count),
                                      on_screen(at, {x + kIcon + 3, r.y0, x + kCountColumn - 2, r.y1}), text, clip);
                }
            }
            x += kCountColumn;
        }
    }

    // The scroll bar, when there are more calls than lines: its picture texel for pixel, the
    // knob's stretched over its height.
    const int most = rows() - callout_lines();
    if (most <= 0 || calls_.track.empty()) {
        return;
    }
    if (const UiImage* img = resources_->image(calls_.track_image); img && img->width > 0 && img->height > 0) {
        const UiRect& t = calls_.track;
        list.quad(on_screen(at, t),
                  {0, 0, t.width() / static_cast<float>(img->width), t.height() / static_cast<float>(img->height)},
                  img->texture, 0xffffffffu, clip, t.height() > static_cast<float>(img->height));
    }
    if (const UiImage* img = resources_->image(calls_.knob_image); img && img->height > 0) {
        const UiRect& l = calls_.lane;
        const float y = l.y0 + (l.height() - calls_.knob_height) * static_cast<float>(first_call_) /
                                   static_cast<float>(most);
        picture(calls_.knob_image, {l.x0, y, l.x1, y + calls_.knob_height},
                std::min(1.0f, calls_.knob_height / static_cast<float>(img->height)));
    }
}

} // namespace oe::ui
