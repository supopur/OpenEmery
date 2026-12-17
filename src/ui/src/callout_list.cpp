#include "oe/ui/callout_list.hpp"

#include "panel_style.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::ui {
namespace {

using model::UiHAlign;
using render::UiRect;
using namespace style;

// Layout pixels.
constexpr float kTabWidth = 96, kTabHeight = 18, kTabTop = 2;
constexpr float kListWidth = 380;
constexpr float kLine = 20;
constexpr float kBar = 5;                            // the urgency strip
constexpr float kNameEnd = 232;                      // from the list's left
constexpr float kTimeEnd = 278;
constexpr float kIconWidth = 20, kIconHeight = 15;   // the minimap buttons' pictures, smaller
constexpr float kColumn = 50;                        // an icon and its count
constexpr int kTab = -2;

const char* const kFireIcon = "base:UI/Game/radar/fire_on.dds";
const char* const kCasualtyIcon = "base:UI/Game/radar/injuries_on.dds";

std::uint32_t colour_of(CalloutColour c) {
    switch (c) {
    case CalloutColour::Grey:
        return rgba(128, 130, 136);
    case CalloutColour::Orange:
        return rgba(236, 148, 38);
    case CalloutColour::Red:
        break;
    }
    return rgba(226, 54, 44);
}

std::string clock(double seconds) {
    const int total = static_cast<int>(std::clamp(seconds, 0.0, 359999.0));
    std::string out = std::to_string(total / 60);
    out += total % 60 < 10 ? ":0" : ":";
    out += std::to_string(total % 60);
    return out;
}

bool inside(const UiRect& r, float x, float y) {
    return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1;
}

} // namespace

void CalloutList::set_rows(std::vector<CalloutRow> rows) {
    rows_ = std::move(rows);
    first_ = std::clamp(first_, 0, std::max(0, static_cast<int>(rows_.size()) - kShown));
}

int CalloutList::rows_shown() const {
    return std::min(kShown, static_cast<int>(rows_.size()) - first_);
}

UiRect CalloutList::row(int line) const {
    const float x = (width_ - kListWidth) / 2;
    const float y = top_ / scale_ + kTabTop + kTabHeight + 2 + static_cast<float>(line) * kLine;
    return {x, y, x + kListWidth, y + kLine};
}

UiRect CalloutList::to_screen(const UiRect& r) const {
    return {r.x0 * scale_, r.y0 * scale_, r.x1 * scale_, r.y1 * scale_};
}

UiRect CalloutList::tab_rect() const {
    if (rows_.empty()) {
        return {};
    }
    const float x = (width_ - kTabWidth) / 2;
    const float y = top_ / scale_ + kTabTop;
    return to_screen({x, y, x + kTabWidth, y + kTabHeight});
}

UiRect CalloutList::name_rect(std::uint32_t id) const {
    for (int line = 0; open_ && line < rows_shown(); ++line) {
        if (rows_[static_cast<std::size_t>(first_ + line)].id == id) {
            const UiRect r = row(line);
            return to_screen({r.x0 + kBar, r.y0, r.x0 + kNameEnd, r.y1});
        }
    }
    return {};
}

std::optional<std::uint32_t> CalloutList::update(const HudInput& input, float wheel, float width, float height,
                                                 float scale) {
    (void)height;
    scale_ = scale > 0 ? scale : 1;
    width_ = width / scale_;
    mouse_x_ = input.mouse_x;
    mouse_y_ = input.mouse_y;
    hover_ = -1;
    hover_icon_ = 0;
    hover_tab_ = false;
    captures_ = false;
    if (rows_.empty()) {
        held_ = -1;
        return std::nullopt;
    }
    const float x = input.mouse_x / scale_, y = input.mouse_y / scale_;
    hover_tab_ = inside(tab_rect(), input.mouse_x, input.mouse_y);
    captures_ = hover_tab_;
    for (int line = 0; open_ && line < rows_shown(); ++line) {
        const UiRect r = row(line);
        if (!inside(r, x, y)) {
            continue;
        }
        captures_ = true;
        hover_ = line;
        const float at = x - r.x0;
        hover_icon_ = at >= kTimeEnd + kColumn ? 2 : at >= kTimeEnd ? 1 : 0;
        break;
    }
    if (captures_ && wheel != 0 && open_) {
        const int most = std::max(0, static_cast<int>(rows_.size()) - kShown);
        first_ = std::clamp(first_ + (wheel > 0 ? -1 : 1), 0, most);
    }
    // A click is a press and a release on the same thing.
    const int under = hover_tab_ ? kTab : hover_ >= 0 && x - row(hover_).x0 < kNameEnd ? hover_ : -1;
    if (input.left_pressed) {
        held_ = under;
    }
    captures_ = captures_ || (held_ != -1 && input.left_down);
    std::optional<std::uint32_t> clicked;
    if (input.left_released) {
        if (held_ == under && under == kTab) {
            toggle();
        } else if (held_ == under && under >= 0 && under < rows_shown()) {
            clicked = rows_[static_cast<std::size_t>(first_ + under)].id;
        }
        held_ = -1;
    }
    return clicked;
}

void CalloutList::draw_box(render::UiDrawList& list, const UiRect& r, std::uint32_t color,
                           std::uint32_t border) const {
    style::draw_box(list, to_screen(r), color, border, scale_);
}

void CalloutList::draw_text(render::UiDrawList& list, const std::string& s, const UiRect& r, std::uint32_t color,
                            UiHAlign halign, bool wrap) const {
    render::UiTextStyle st = text_style(*resources_, scale_, color);
    st.halign = halign;
    st.single_line = !wrap;
    const UiRect box = to_screen(r);
    render::draw_text(list, s, box, st, box);
}

void CalloutList::draw(render::UiDrawList& list) const {
    if (rows_.empty()) {
        return;
    }
    const auto picture = [&](const char* path, const UiRect& r) {
        if (const UiImage* img = resources_->image(path)) {
            const UiRect screen{-1e6f, -1e6f, 1e6f, 1e6f};
            list.quad(to_screen(r), {0, 0, 1, 1}, img->texture, 0xffffffffu, screen);
        }
    };
    // The tab: the number of calls, in the colour of the most urgent.
    CalloutColour worst = CalloutColour::Grey;
    for (const CalloutRow& c : rows_) {
        worst = std::max(worst, c.colour);
    }
    const float tx = (width_ - kTabWidth) / 2;
    const float ty = top_ / scale_ + kTabTop;
    const UiRect tab{tx, ty, tx + kTabWidth, ty + kTabHeight};
    draw_box(list, tab, hover_tab_ ? kButtonOver : kTitle, kBorder);
    draw_box(list, {tab.x0 + 1, tab.y0 + 1, tab.x0 + 1 + kBar, tab.y1 - 1}, colour_of(worst));
    draw_text(list, "Calls " + std::to_string(rows_.size()), tab, kText, UiHAlign::Center);

    const int shown = open_ ? rows_shown() : 0;
    if (shown > 0) {
        const UiRect first = row(0), last = row(shown - 1);
        draw_box(list, {first.x0 - 1, first.y0 - 1, last.x1 + 1, last.y1 + 1}, kPanel, kBorder);
    }
    for (int line = 0; line < shown; ++line) {
        const CalloutRow& c = rows_[static_cast<std::size_t>(first_ + line)];
        const UiRect r = row(line);
        if (line == hover_) {
            draw_box(list, r, kRowOver);
        }
        draw_box(list, {r.x0, r.y0 + 1, r.x0 + kBar, r.y1 - 1}, colour_of(c.colour));
        const std::uint32_t color = c.colour == CalloutColour::Grey ? kDim : kText;
        draw_text(list, resources_->strings().text(c.title), {r.x0 + kBar + 5, r.y0, r.x0 + kNameEnd - 4, r.y1},
                  color);
        draw_text(list, clock(c.age), {r.x0 + kNameEnd, r.y0, r.x0 + kTimeEnd - 6, r.y1}, kDim, UiHAlign::Right);
        const auto count = [&](int n, const char* icon, float at) {
            if (n > 0) {
                const float y = r.y0 + (kLine - kIconHeight) / 2;
                picture(icon, {r.x0 + at, y, r.x0 + at + kIconWidth, y + kIconHeight});
                draw_text(list, std::to_string(n), {r.x0 + at + kIconWidth + 3, r.y0, r.x0 + at + kColumn, r.y1},
                          color);
            }
        };
        count(c.casualties, kCasualtyIcon, kTimeEnd);
        count(c.fires, kFireIcon, kTimeEnd + kColumn);
    }

    // The tooltip, under the pointer.
    std::string tip;
    if (hover_tab_) {
        tip = "Calls (Tab)";
    } else if (hover_ >= 0 && hover_ < shown) {
        const CalloutRow& c = rows_[static_cast<std::size_t>(first_ + hover_)];
        const float at = mouse_x_ / scale_ - row(hover_).x0;
        if (at < kNameEnd) {
            tip = "Show on map";
        } else if (hover_icon_ == 1 && c.casualties > 0) {
            tip = "Casualties";
        } else if (hover_icon_ == 2 && c.fires > 0) {
            tip = "Fires";
        }
    }
    if (tip.empty()) {
        return;
    }
    render::UiTextStyle st = text_style(*resources_, 1, kText);
    const float w = render::text_width(tip, st) + 8;
    const float x = std::clamp(mouse_x_ / scale_ + 12, 0.0f, std::max(0.0f, width_ - w));
    const float y = mouse_y_ / scale_ + 18;
    const UiRect box{x, y, x + w, y + 16};
    draw_box(list, box, kTooltip, kBorder);
    draw_text(list, tip, box, kText, UiHAlign::Center);
}

} // namespace oe::ui
