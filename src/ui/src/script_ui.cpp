#include "oe/ui/script_ui.hpp"

#include "panel_style.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace oe::ui {
namespace {

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

using model::UiHAlign;
using model::Widget;
using model::WidgetKind;
using render::UiRect;
using namespace style;

// Layout pixels.
constexpr float kMargin = 8;    // from the screen's edges
constexpr float kPad = 8;       // inside a panel
constexpr float kGap = 4;       // between elements
constexpr float kPanelGap = 6;  // between stacked panels
constexpr float kButtonHeight = 22;
constexpr float kButtonPad = 10;
constexpr float kButtonMin = 70;
constexpr float kIconWidth = 45, kIconHeight = 30; // a command button
constexpr float kBox = 14;       // a checkbox's square
constexpr float kProgressWidth = 140, kProgressHeight = 10;
constexpr float kRow = 18;       // a list row
constexpr float kListMin = 150;
constexpr float kArrow = 16;     // a list's scroll arrows
constexpr float kFieldWidth = 160; // a text field
constexpr float kImageMax = 256; // an image without a size is cut to this
constexpr float kTooltipWidth = 260;
constexpr float kLabelHeight = 18, kLabelIcon = 14; // a world label
constexpr float kStripPad = 2;                      // inside a HUD strip
constexpr float kClose = 18;                        // the X of a full-screen menu
constexpr float kFullWidth = 640, kFullHeight = 420; // its least size
constexpr std::uint32_t kBackdrop = style::rgba(0, 0, 0, 150);

bool is_strip(const Widget& w) {
    return w.kind == WidgetKind::Panel &&
           (w.anchor == model::UiAnchor::CommandBar || w.anchor == model::UiAnchor::InfoBar);
}
bool is_fullscreen(const Widget& w) {
    return w.kind == WidgetKind::Panel && w.anchor == model::UiAnchor::Fullscreen;
}

bool is_container(WidgetKind k) {
    return k == WidgetKind::Panel || k == WidgetKind::Row || k == WidgetKind::Column;
}

// Which side of the screen an anchor is on: -1 left or top, 0 middle, 1 right or bottom.
int horizontal(model::UiAnchor a) {
    return static_cast<int>(a) % 3 - 1;
}
int vertical(model::UiAnchor a) {
    return static_cast<int>(a) / 3 - 1;
}

std::string with_device(const std::string& path) {
    return path.find(':') == std::string::npos ? "mod:" + path : path;
}

} // namespace

const std::string& ScriptUi::text(const std::string& id_or_text) const {
    return resources_->strings().text(id_or_text);
}

render::UiTextStyle ScriptUi::style(std::uint32_t color, bool title) const {
    return ui::style::text_style(*resources_, scale_, color, title);
}

float ScriptUi::line_height() const {
    const render::UiFont* f = resources_->font(kFont);
    return f ? f->line_height() : 14.0f;
}

float ScriptUi::text_width_of(const std::string& s, bool title) const {
    render::UiTextStyle st = style(kText, title);
    st.scale = 1;
    return render::text_width(s, st);
}

int ScriptUi::rows_shown(const Widget& w) const {
    return std::clamp(w.rows, 1, 32);
}

int ScriptUi::first_row(const Node& n) const {
    const auto it = scroll_.find(n.widget->id);
    const int most = std::max(0, static_cast<int>(n.widget->items.size()) - rows_shown(*n.widget));
    return it == scroll_.end() ? 0 : std::clamp(it->second, 0, most);
}

void ScriptUi::measure(int i) {
    Node& n = nodes_[static_cast<std::size_t>(i)];
    const Widget& w = *n.widget;
    const float line = line_height();
    float width = 0, height = 0;
    switch (w.kind) {
    case WidgetKind::Dialog: // a mod's own window: apply_dialog draws it
    case WidgetKind::MapMarker: // on the minimap (ui::Hud)
    case WidgetKind::Document: // a mod's HTML page (oe::webui)
        break;
    case WidgetKind::TextInput:
        width = kFieldWidth;
        height = kButtonHeight;
        break;
    case WidgetKind::Panel:
    case WidgetKind::Column: {
        if (is_strip(w)) { // side by side, without a frame
            int shown = 0;
            for (const int c : n.children) {
                measure(c);
                const Node& k = nodes_[static_cast<std::size_t>(c)];
                height = std::max(height, k.height);
                width += (shown++ > 0 ? kGap : 0.0f) + k.width;
            }
            width += 2 * kStripPad;
            height += 2 * kStripPad;
            break;
        }
        int shown = 0;
        for (const int c : n.children) {
            measure(c);
            const Node& k = nodes_[static_cast<std::size_t>(c)];
            width = std::max(width, k.width);
            height += (shown++ > 0 ? kGap : 0.0f) + k.height;
        }
        if (w.kind == WidgetKind::Panel) {
            const bool title = !w.text.empty();
            if (title) {
                width = std::max(width, text_width_of(text(w.text), true));
            }
            width += 2 * kPad;
            height += 2 * kPad + (title ? line + 6 : 0.0f);
            if (title && shown == 0) {
                height -= kPad;
            }
        }
        break;
    }
    case WidgetKind::Row: {
        int shown = 0;
        for (const int c : n.children) {
            measure(c);
            const Node& k = nodes_[static_cast<std::size_t>(c)];
            height = std::max(height, k.height);
            width += (shown++ > 0 ? kGap : 0.0f) + k.width;
        }
        break;
    }
    case WidgetKind::Label:
        width = text_width_of(text(w.text));
        height = line;
        break;
    case WidgetKind::WorldLabel:
        width = (w.icon.empty() ? 0.0f : kLabelIcon + 4) + text_width_of(text(w.text)) + 8;
        height = kLabelHeight;
        break;
    case WidgetKind::Button:
        if (!w.icon.empty()) {
            width = kIconWidth;
            height = kIconHeight;
        } else {
            width = std::max(kButtonMin, text_width_of(text(w.text)) + 2 * kButtonPad);
            height = kButtonHeight;
        }
        break;
    case WidgetKind::Checkbox:
        width = kBox + (w.text.empty() ? 0.0f : 6 + text_width_of(text(w.text)));
        height = std::max(kBox, line);
        break;
    case WidgetKind::Progress:
        width = kProgressWidth;
        height = kProgressHeight;
        break;
    case WidgetKind::Image: {
        const UiImage* img = w.icon.empty() ? nullptr : resources_->image(n.icons[0]);
        width = img ? std::min(static_cast<float>(img->width), kImageMax) : 32.0f;
        height = img ? std::min(static_cast<float>(img->height), kImageMax) : 32.0f;
        break;
    }
    case WidgetKind::List: {
        width = kListMin;
        for (const model::WidgetItem& item : w.items) {
            width = std::max(width, text_width_of(text(item.text)) + 8);
        }
        if (static_cast<int>(w.items.size()) > rows_shown(w)) {
            width += kArrow;
        }
        height = static_cast<float>(rows_shown(w)) * kRow;
        break;
    }
    }
    n.width = w.width > 0 ? static_cast<float>(w.width) : width;
    n.height = w.height > 0 ? static_cast<float>(w.height) : height;
}

void ScriptUi::place(int i, float x, float y) {
    Node& n = nodes_[static_cast<std::size_t>(i)];
    n.rect = {x, y, x + n.width, y + n.height};
    const Widget& w = *n.widget;
    if (is_strip(w)) {
        x += kStripPad;
        y += kStripPad;
    } else if (w.kind == WidgetKind::Panel) {
        x += kPad;
        y += kPad + (w.text.empty() ? 0.0f : line_height() + 6);
    }
    for (const int c : n.children) {
        const Node& k = nodes_[static_cast<std::size_t>(c)];
        place(c, x, y);
        if (w.kind == WidgetKind::Row || is_strip(w)) {
            x += k.width + kGap;
        } else {
            y += k.height + kGap;
        }
    }
}

void ScriptUi::layout(float width, float height) {
    nodes_.clear();
    panels_.clear();
    all_labels_.clear();
    labels_.clear();
    fullscreen_ = -1;
    if (!view_) {
        return;
    }
    // Elements come sorted by id, parents before children. A hidden one and everything in
    // it is left out.
    std::unordered_map<std::uint32_t, int> index;
    nodes_.reserve(view_->widgets.size());
    for (const Widget& w : view_->widgets) {
        if (!w.visible) {
            continue;
        }
        int parent = -1;
        if (w.parent != 0) {
            const auto it = index.find(w.parent);
            if (it == index.end()) {
                continue;
            }
            parent = it->second;
            if (!is_container(nodes_[static_cast<std::size_t>(parent)].widget->kind)) {
                continue;
            }
        } else if (w.kind != WidgetKind::Panel && w.kind != WidgetKind::WorldLabel) {
            continue; // dialogs and map markers are not laid out here
        }
        const int i = static_cast<int>(nodes_.size());
        Node n;
        n.widget = &w;
        n.parent = parent;
        n.enabled = w.enabled && (parent < 0 || nodes_[static_cast<std::size_t>(parent)].enabled);
        if (w.kind == WidgetKind::Button && !w.icon.empty()) {
            const std::string base = "mod:UI/Game/Icons/Commands/" + w.icon;
            n.icons = {base + "_normal.dds", base + "_over.dds", base + "_mousedown.dds", base + "_disable.dds"};
        } else if (w.kind == WidgetKind::Image || w.kind == WidgetKind::WorldLabel) {
            n.icons[0] = w.icon.empty() ? std::string() : with_device(w.icon);
        } else if (w.kind == WidgetKind::Checkbox) {
            n.icons = {"base:UI/check_off.tga", "base:UI/check_on.tga", {}, {}};
        }
        index.emplace(w.id, i);
        nodes_.push_back(std::move(n));
        if (parent >= 0) {
            nodes_[static_cast<std::size_t>(parent)].children.push_back(i);
        } else if (w.kind == WidgetKind::WorldLabel) {
            all_labels_.push_back(i);
        } else {
            panels_.push_back(i);
            if (is_fullscreen(w)) {
                fullscreen_ = i;
            }
        }
    }
    for (const int p : panels_) {
        measure(p);
    }
    for (const int l : all_labels_) {
        measure(l);
    }
    // How far the stack of panels without an offset on each anchor has grown.
    std::array<float, model::kUiAnchorCount> used{};
    std::array<float, model::kUiAnchorCount> total{};
    for (const int p : panels_) {
        const Node& n = nodes_[static_cast<std::size_t>(p)];
        const auto a = static_cast<std::size_t>(n.widget->anchor);
        if (n.widget->x == 0 && n.widget->y == 0 && !is_strip(*n.widget) && !is_fullscreen(*n.widget)) {
            total[a] += n.height + kPanelGap;
        }
    }
    // Strips side by side from the left edge of the part of the HUD they belong to.
    std::array<float, 2> strip_used{};
    for (const int p : panels_) {
        Node& n = nodes_[static_cast<std::size_t>(p)];
        const Widget& w = *n.widget;
        if (is_fullscreen(w)) {
            n.width = std::max(n.width, std::min(kFullWidth, width - 40));
            n.height = std::max(n.height, std::min(kFullHeight, height - 40));
            place(p, std::round((width - n.width) * 0.5f), std::round((height - n.height) * 0.5f));
            continue;
        }
        if (is_strip(w)) {
            const bool command = w.anchor == model::UiAnchor::CommandBar;
            const UiRect& shown = command ? command_bar_ : info_bar_;
            const float left = shown.empty() ? kMargin : shown.x0 / scale_ + 8;
            const float top = shown.empty() ? height - kMargin - 24 : shown.y0 / scale_;
            float& strip = strip_used[command ? 0 : 1];
            float x = left + strip + static_cast<float>(w.x);
            float y = top - n.height - 2 - static_cast<float>(w.y);
            strip += n.width + kPanelGap;
            x = std::max(0.0f, std::min(x, width - n.width));
            y = std::max(0.0f, std::min(y, height - n.height));
            place(p, std::round(x), std::round(y));
            continue;
        }
        const auto a = static_cast<std::size_t>(w.anchor);
        const int h = horizontal(w.anchor), v = vertical(w.anchor);
        const bool stacked = w.x == 0 && w.y == 0;
        float x = h < 0 ? kMargin : h > 0 ? width - kMargin - n.width : (width - n.width) * 0.5f;
        float y = 0;
        if (v < 0) {
            y = kMargin + (stacked ? used[a] : 0.0f);
        } else if (v > 0) {
            y = height - kMargin - n.height - (stacked ? used[a] : 0.0f);
        } else {
            y = stacked ? (height - total[a] + kPanelGap) * 0.5f + used[a] : (height - n.height) * 0.5f;
        }
        if (stacked) {
            used[a] += n.height + kPanelGap;
        }
        // Offsets go from the anchor toward the middle.
        x += static_cast<float>(h > 0 ? -w.x : w.x);
        y += static_cast<float>(v > 0 ? -w.y : w.y);
        x = std::max(0.0f, std::min(x, width - n.width));
        y = std::max(0.0f, std::min(y, height - n.height));
        place(p, std::round(x), std::round(y));
    }
}

ScriptUi::Hit ScriptUi::pick(float x, float y) const {
    // A full-screen menu covers everything: a click outside it is nobody's.
    if (fullscreen_ >= 0) {
        const UiRect& r = nodes_[static_cast<std::size_t>(fullscreen_)].rect;
        if (r.contains(x, y)) {
            if (UiRect{r.x1 - kClose - 4, r.y0 + 4, r.x1 - 4, r.y0 + 4 + kClose}.contains(x, y)) {
                return Hit{fullscreen_, -1, 0, true};
            }
            return pick_in(fullscreen_, x, y);
        }
        return Hit{fullscreen_, -1, 0};
    }
    // Panels made later are on top.
    for (auto it = panels_.rbegin(); it != panels_.rend(); ++it) {
        if (nodes_[static_cast<std::size_t>(*it)].rect.contains(x, y)) {
            return pick_in(*it, x, y);
        }
    }
    // World labels are under the panels.
    for (auto it = labels_.rbegin(); it != labels_.rend(); ++it) {
        if (nodes_[static_cast<std::size_t>(*it)].rect.contains(x, y)) {
            return Hit{*it, -1, 0};
        }
    }
    return {};
}

ScriptUi::Hit ScriptUi::pick_in(int panel, float x, float y) const {
    {
        Hit hit{panel, -1, 0};
        for (bool down = true; down;) {
            down = false;
            for (const int c : nodes_[static_cast<std::size_t>(hit.node)].children) {
                if (nodes_[static_cast<std::size_t>(c)].rect.contains(x, y)) {
                    hit.node = c;
                    down = true;
                    break;
                }
            }
        }
        const Node& n = nodes_[static_cast<std::size_t>(hit.node)];
        if (n.widget->kind == WidgetKind::List) {
            const bool scrolls = static_cast<int>(n.widget->items.size()) > rows_shown(*n.widget);
            const int line = static_cast<int>((y - n.rect.y0) / kRow);
            if (scrolls && x >= n.rect.x1 - kArrow) {
                hit.arrow = y < n.rect.y0 + kRow ? -1 : y >= n.rect.y1 - kRow ? 1 : 0;
            } else if (const int row = first_row(n) + line;
                       line < rows_shown(*n.widget) && row < static_cast<int>(n.widget->items.size())) {
                hit.row = row;
            }
        }
        return hit;
    }
}

void ScriptUi::place_labels() {
    labels_.clear();
    for (const int i : all_labels_) {
        Node& n = nodes_[static_cast<std::size_t>(i)];
        float sx = 0, sy = 0;
        if (!projector_ || !projector_(*n.widget, sx, sy)) {
            continue;
        }
        const float cx = sx / scale_, cy = sy / scale_;
        n.rect = {std::round(cx - n.width * 0.5f), std::round(cy - n.height), std::round(cx + n.width * 0.5f),
                  std::round(cy)};
        labels_.push_back(i);
    }
}

void ScriptUi::set_hud_rects(const UiRect& command_bar, const UiRect& info_bar) {
    if (!(command_bar == command_bar_) || !(info_bar == info_bar_)) {
        command_bar_ = command_bar;
        info_bar_ = info_bar;
        rects_changed_ = true;
    }
}

std::optional<ScriptUiEvent> ScriptUi::close_fullscreen() const {
    if (fullscreen_ < 0) {
        return std::nullopt;
    }
    return ScriptUiEvent{nodes_[static_cast<std::size_t>(fullscreen_)].widget->id, model::UiInputKind::Click, 0};
}

void ScriptUi::update(const std::shared_ptr<const model::ScriptUiView>& view, const HudInput& input, float wheel,
                      float width, float height, float scale, std::vector<ScriptUiEvent>& out) {
    const float lw = scale > 0 ? width / scale : width, lh = scale > 0 ? height / scale : height;
    const bool relayout = view != view_ || lw != layout_width_ || lh != layout_height_ || rects_changed_;
    rects_changed_ = false;
    scale_ = scale > 0 ? scale : 1;
    if (relayout) {
        view_ = view;
        layout_width_ = lw;
        layout_height_ = lh;
        layout(lw, lh);
        // A list whose selection changed shows it.
        for (const Node& n : nodes_) {
            const Widget& w = *n.widget;
            if (w.kind != WidgetKind::List) {
                continue;
            }
            const auto [it, fresh] = selected_.try_emplace(w.id, w.selected);
            if ((fresh || it->second != w.selected) && w.selected >= 0) {
                int& first = scroll_[w.id];
                first = std::clamp(first, std::max(0, w.selected - rows_shown(w) + 1), w.selected);
            }
            it->second = w.selected;
        }
    }
    hover_ = {};
    held_ = {};
    tooltip_.clear();
    captures_ = false;
    mouse_x_ = input.mouse_x;
    mouse_y_ = input.mouse_y;
    update_dialogs(input, out);
    if (nodes_.empty()) {
        held_widget_ = 0;
        focus_ = 0;
        captures_ = over_dialog_;
        return;
    }
    place_labels();
    const float x = input.mouse_x / scale_, y = input.mouse_y / scale_;
    hover_ = input.mouse_x >= 0 ? pick(x, y) : Hit{};
    // A label with no callback lets the pointer through (its tooltip still shows).
    const bool through = hover_.node >= 0 && nodes_[static_cast<std::size_t>(hover_.node)].widget->kind ==
                                                 WidgetKind::WorldLabel &&
                         !nodes_[static_cast<std::size_t>(hover_.node)].widget->checked;

    if (hover_.node >= 0) {
        const Node& n = nodes_[static_cast<std::size_t>(hover_.node)];
        const Widget& w = *n.widget;
        const std::string* tip = &w.tooltip;
        if (hover_.row >= 0 && !w.items[static_cast<std::size_t>(hover_.row)].tooltip.empty()) {
            tip = &w.items[static_cast<std::size_t>(hover_.row)].tooltip;
        }
        if (!tip->empty()) {
            tooltip_ = text(*tip);
        }
        if (w.kind == WidgetKind::List && wheel != 0) {
            int& first = scroll_[w.id];
            first = first_row(n) - static_cast<int>(std::lround(wheel > 0 ? std::max(wheel, 1.0f)
                                                                            : std::min(wheel, -1.0f)));
            first = first_row(n);
        }
    }

    update_field(input, out);

    // A press holds an element; letting go over the same one does it.
    if (input.left_pressed && hover_.node >= 0 && !through) {
        held_widget_ = nodes_[static_cast<std::size_t>(hover_.node)].widget->id;
    }
    if (held_widget_ != 0 && hover_.node >= 0 &&
        nodes_[static_cast<std::size_t>(hover_.node)].widget->id == held_widget_) {
        held_ = hover_;
    }
    if (input.left_released && held_widget_ != 0) {
        if (held_.node >= 0) {
            const Node& n = nodes_[static_cast<std::size_t>(held_.node)];
            const Widget& w = *n.widget;
            if (held_.close) {
                out.push_back({w.id, model::UiInputKind::Click, 0});
            } else if (held_.arrow != 0) {
                int& first = scroll_[w.id];
                first = first_row(n) + held_.arrow;
                first = first_row(n);
            } else if (n.enabled && (w.kind == WidgetKind::Button ||
                                     (w.kind == WidgetKind::WorldLabel && w.checked))) {
                out.push_back({w.id, model::UiInputKind::Click, 0});
            } else if (n.enabled && w.kind == WidgetKind::Checkbox) {
                out.push_back({w.id, model::UiInputKind::Toggle, w.checked ? 0 : 1});
            } else if (n.enabled && w.kind == WidgetKind::List && held_.row >= 0) {
                out.push_back({w.id, model::UiInputKind::Select, held_.row});
            }
        }
        held_widget_ = 0;
        held_ = {};
    } else if (!input.left_down && !input.left_pressed) {
        held_widget_ = 0;
    }
    captures_ = (hover_.node >= 0 && !through) || held_widget_ != 0 || fullscreen_ >= 0 || over_dialog_;
}

void ScriptUi::commit_field(std::vector<ScriptUiEvent>& out) {
    if (focus_ != 0 && edit_.text() != focus_start_) {
        out.push_back({focus_, model::UiInputKind::Text, 0, edit_.text()});
    }
    focus_ = 0;
}

void ScriptUi::update_field(const HudInput& input, std::vector<ScriptUiEvent>& out) {
    const auto start = [&](const Widget& w) {
        focus_start_ = w.text;
        edit_.reset(w.text, static_cast<std::size_t>(std::max(w.max_length, 0)), model::kMaxWidgetText);
    };
    if (focus_ != 0) {
        const Node* field = nullptr;
        for (const Node& n : nodes_) {
            if (n.widget->id == focus_ && n.enabled) {
                field = &n;
            }
        }
        if (!field) {
            focus_ = 0; // hidden, disabled or gone: nothing is sent
        } else if (field->widget->text != focus_start_) {
            start(*field->widget); // a script changed it
        }
    }
    for (const model::TextInputEvent& event : input.typed) {
        if (focus_ == 0) {
            break;
        }
        if (event.kind == model::TextInputEvent::Kind::Commit) {
            commit_field(out);
        } else if (event.kind == model::TextInputEvent::Kind::Cancel) {
            focus_ = 0;
        } else {
            edit_.apply(event);
        }
    }
    if (!input.left_pressed && !input.right_pressed) {
        return;
    }
    const Node* target = nullptr;
    if (input.left_pressed && hover_.node >= 0 && !hover_.close) {
        const Node& n = nodes_[static_cast<std::size_t>(hover_.node)];
        if (n.widget->kind == WidgetKind::TextInput && n.enabled) {
            target = &n;
        }
    }
    if (focus_ != 0 && (!target || target->widget->id != focus_)) {
        commit_field(out); // focus lost
    }
    if (target && focus_ == 0) {
        focus_ = target->widget->id;
        start(*target->widget);
    }
}

UiRect ScriptUi::to_screen(const UiRect& r) const {
    return {std::round(r.x0 * scale_), std::round(r.y0 * scale_), std::round(r.x1 * scale_),
            std::round(r.y1 * scale_)};
}

UiRect ScriptUi::rect(std::uint32_t widget) const {
    for (const Node& n : nodes_) {
        if (n.widget->id == widget) {
            return to_screen(n.rect);
        }
    }
    return {};
}

UiRect ScriptUi::row_rect(std::uint32_t list, int row) const {
    for (const Node& n : nodes_) {
        if (n.widget->id != list || n.widget->kind != WidgetKind::List) {
            continue;
        }
        const int line = row - first_row(n);
        if (line < 0 || line >= rows_shown(*n.widget) || row >= static_cast<int>(n.widget->items.size())) {
            return {};
        }
        const float y = n.rect.y0 + static_cast<float>(line) * kRow;
        return to_screen({n.rect.x0, y, n.rect.x1, y + kRow});
    }
    return {};
}

void ScriptUi::draw_box(render::UiDrawList& list, const UiRect& r, std::uint32_t color,
                        std::uint32_t border) const {
    ui::style::draw_box(list, to_screen(r), color, border, scale_);
}

void ScriptUi::draw_label(render::UiDrawList& list, const std::string& s, const UiRect& r, std::uint32_t color,
                          UiHAlign halign, bool title) const {
    render::UiTextStyle st = style(color, title);
    st.halign = halign;
    const UiRect box = to_screen(r);
    render::draw_text(list, s, box, st, box);
}

void ScriptUi::draw_picture(render::UiDrawList& list, const std::string& path, const UiRect& r) const {
    const UiImage* img = path.empty() ? nullptr : resources_->image(path);
    if (img) {
        const UiRect screen{-1e6f, -1e6f, 1e6f, 1e6f};
        list.quad(to_screen(r), {0, 0, 1, 1}, img->texture, 0xffffffffu, screen);
    }
}

void ScriptUi::draw_node(render::UiDrawList& list, int i) const {
    const Node& n = nodes_[static_cast<std::size_t>(i)];
    const Widget& w = *n.widget;
    const bool hovered = hover_.node == i;
    const bool held = held_.node == i;
    const std::uint32_t color = n.enabled ? kText : kDim;
    const UiRect& r = n.rect;
    switch (w.kind) {
    case WidgetKind::Dialog: // a mod's own window: apply_dialog draws it
    case WidgetKind::MapMarker: // on the minimap (ui::Hud)
    case WidgetKind::Document: // a mod's HTML page (oe::webui)
        break;
    case WidgetKind::TextInput: {
        const bool focused = focus_ == w.id;
        draw_box(list, r, kList, focused || (hovered && n.enabled) ? kText : kBorder);
        const std::string& shown = focused ? edit_.text() : w.text; // typed text, not a string table id
        const float room = r.width() - 8;
        const float caret = focused ? text_width_of(shown.substr(0, edit_.caret())) : 0.0f;
        const float left = r.x0 + 4 - std::max(0.0f, caret - room + 1);
        const UiRect line{left, r.y0, left + text_width_of(shown) + 8, r.y1};
        render::draw_text(list, shown, to_screen(line), style(color), to_screen({r.x0 + 4, r.y0, r.x1 - 4, r.y1}));
        if (focused) {
            draw_box(list, {left + caret, r.y0 + 4, left + caret + 1, r.y1 - 4}, kText);
        }
        break;
    }
    case WidgetKind::Panel:
        if (is_strip(w)) {
            break; // only its elements
        }
        draw_box(list, r, kPanel, kBorder);
        if (!w.text.empty()) {
            const bool full = is_fullscreen(w);
            const UiRect title{r.x0 + 1, r.y0 + 1, r.x1 - 1, r.y0 + std::max(line_height() + 7, full ? kClose + 8 : 0.0f)};
            draw_box(list, title, kTitle);
            draw_label(list, text(w.text), {r.x0 + kPad, title.y0, r.x1 - kPad - (full ? kClose + 8 : 0.0f), title.y1},
                       color, UiHAlign::Left, true);
        }
        if (is_fullscreen(w)) {
            const UiRect x{r.x1 - kClose - 4, r.y0 + 4, r.x1 - 4, r.y0 + 4 + kClose};
            draw_box(list, x, hovered && hover_.close ? kButtonOver : kButton, kBorder);
            draw_label(list, "X", x, kText, UiHAlign::Center);
        }
        break;
    case WidgetKind::WorldLabel: {
        draw_box(list, r, kPanel, w.checked && hovered ? kText : kBorder);
        float left = r.x0 + 4;
        if (!w.icon.empty()) {
            draw_picture(list, n.icons[0], {left, r.y0 + 2, left + kLabelIcon, r.y1 - 2});
            left += kLabelIcon + 4;
        }
        draw_label(list, text(w.text), {left, r.y0, r.x1 - 4, r.y1}, kText);
        break;
    }
    case WidgetKind::Row:
    case WidgetKind::Column:
        break;
    case WidgetKind::Label:
        draw_label(list, text(w.text), r, w.color != 0 && n.enabled ? w.color : color);
        break;
    case WidgetKind::Button: {
        const int state = !n.enabled ? 3 : (held || w.checked) ? 2 : hovered ? 1 : 0; // a shown tab is pressed
        if (!w.icon.empty()) {
            const std::string* path = &n.icons[static_cast<std::size_t>(state)];
            if (!resources_->image(*path)) {
                path = &n.icons[0];
            }
            if (resources_->image(*path)) {
                draw_picture(list, *path, r);
                break;
            }
        }
        draw_box(list, r, state == 3 ? kButtonOff : state == 2 ? kButtonDown : state == 1 ? kButtonOver : kButton,
                 kBorder);
        const float push = state == 2 ? 1.0f : 0.0f;
        draw_label(list, text(w.icon.empty() ? w.text : w.icon), {r.x0 + push, r.y0 + push, r.x1 + push, r.y1 + push},
                   color, UiHAlign::Center);
        break;
    }
    case WidgetKind::Checkbox: {
        const float top = std::round((r.y0 + r.y1 - kBox) * 0.5f);
        const UiRect box{r.x0, top, r.x0 + kBox, top + kBox};
        const std::string& picture = n.icons[w.checked ? 1 : 0];
        if (resources_->image(picture)) {
            draw_picture(list, picture, box);
        } else {
            draw_box(list, box, kList, kBorder);
            if (w.checked) {
                draw_box(list, {box.x0 + 3, box.y0 + 3, box.x1 - 3, box.y1 - 3}, kBarFill);
            }
        }
        if (hovered && n.enabled) {
            draw_box(list, box, 0, kText);
        }
        draw_label(list, text(w.text), {box.x1 + 6, r.y0, r.x1, r.y1}, color);
        break;
    }
    case WidgetKind::Progress: {
        draw_box(list, r, kBarBack, kBorder);
        const float fraction = std::clamp(w.value, 0.0f, 1.0f);
        const std::uint32_t fill = w.color != 0 ? w.color : kBarFill;
        if (fraction > 0 && r.height() > r.width()) {
            const float top = r.y1 - 1 - (r.height() - 2) * fraction;
            draw_box(list, {r.x0 + 1, top, r.x1 - 1, r.y1 - 1}, fill);
        } else if (fraction > 0) {
            draw_box(list, {r.x0 + 1, r.y0 + 1, r.x0 + 1 + (r.width() - 2) * fraction, r.y1 - 1}, fill);
        }
        break;
    }
    case WidgetKind::Image:
        draw_picture(list, n.icons[0], r);
        break;
    case WidgetKind::List: {
        draw_box(list, r, kList, kBorder);
        const bool scrolls = static_cast<int>(w.items.size()) > rows_shown(w);
        const float right = scrolls ? r.x1 - kArrow : r.x1;
        const int first = first_row(n);
        for (int line = 0; line < rows_shown(w); ++line) {
            const int row = first + line;
            if (row >= static_cast<int>(w.items.size())) {
                break;
            }
            const float y = r.y0 + static_cast<float>(line) * kRow;
            const UiRect box{r.x0 + 1, y, right - 1, y + kRow};
            if (row == w.selected) {
                draw_box(list, box, kRowPicked);
            } else if (hovered && hover_.row == row && n.enabled) {
                draw_box(list, box, kRowOver);
            }
            draw_label(list, text(w.items[static_cast<std::size_t>(row)].text), {box.x0 + 4, y, box.x1, y + kRow},
                       color);
        }
        if (scrolls) {
            for (const int arrow : {-1, 1}) {
                const float y = arrow < 0 ? r.y0 : r.y1 - kRow;
                const UiRect box{r.x1 - kArrow, y, r.x1, y + kRow};
                draw_box(list, box, hovered && hover_.arrow == arrow ? kButtonOver : kButton, kBorder);
                draw_label(list, arrow < 0 ? "^" : "v", box, color, UiHAlign::Center);
            }
        }
        break;
    }
    }
    if (list.debug_buttons && n.enabled &&
        (w.kind == WidgetKind::Button || w.kind == WidgetKind::Checkbox ||
         (w.kind == WidgetKind::WorldLabel && w.checked))) {
        list.button_outline(to_screen(r), {0, 0, layout_width_ * scale_, layout_height_ * scale_}, hovered);
    }
    for (const int c : n.children) {
        draw_node(list, c);
    }
}

void ScriptUi::apply_dialog(Dialog& d, const model::Widget& w) {
    Panel& p = *d.panel;
    if (d.applied.lock() != view_) {
        // A reload can remove overrides, including the visibility of the whole dialog.
        for (const int index : d.changed) {
            auto& n = p.node(index);
            n.visible = n.element->kind != model::UiKind::Style;
            n.checked = false;
            n.text.reset();
        }
        d.changed.clear();
        for (const model::WidgetItem& item : w.items) {
            int node = 0; // "": the whole dialog
            if (!item.text.empty()) {
                const auto found = d.ids.find(lower_ascii(item.text));
                if (found == d.ids.end()) continue;
                node = found->second;
            }
            d.changed.push_back(node);
            auto& n = p.node(node);
            n.visible = (item.user & model::kDialogHidden) == 0;
            n.checked = (item.user & model::kDialogChecked) != 0;
            if (item.user & model::kDialogHasText) {
                n.text = item.tooltip;
                // Localized instructions can contain literal backslash-n breaks.
                // Keep the original value for scripts that read it back.
                for (auto pos = n.text->find(R"(\n)"); pos != std::string::npos;
                     pos = n.text->find(R"(\n)", pos + 1)) {
                    n.text->replace(pos, 2, 1, '\n');
                }
            }
        }
        d.applied = view_;
    }
    // Parts in the window's outer thirds stay at that edge of a window of another shape.
    const float dx = layout_width_ - 1024.0f, dy = layout_height_ - 768.0f;
    p.set_rect(0, {0, 0, layout_width_, layout_height_});
    std::size_t k = 0;
    float min_x = layout_width_, min_y = layout_height_, max_x = 0.0f, max_y = 0.0f;
    bool any = false;
    const auto include = [&](const render::UiRect& rect) {
        min_x = std::min(min_x, rect.x0);
        min_y = std::min(min_y, rect.y0);
        max_x = std::max(max_x, rect.x1);
        max_y = std::max(max_y, rect.y1);
        any = true;
    };
    for (const int c : p.node(0).children) {
        const render::UiRect r = d.home[k++];
        const float cx = d.x + (r.x0 + r.x1) * 0.5f, cy = d.y + (r.y0 + r.y1) * 0.5f;
        const float ox = d.x + (cx > 683 ? dx : cx > 341 ? dx * 0.5f : 0.0f);
        const float oy = d.y + (cy > 512 ? dy : cy > 256 ? dy * 0.5f : 0.0f);
        const render::UiRect placed{r.x0 + ox, r.y0 + oy, r.x1 + ox, r.y1 + oy};
        p.set_rect(c, placed);
        // Transparent layout boxes can have padding beyond the screen at any depth.
        const auto visit = [&](auto&& self, int index) -> void {
            const auto& node = p.node(index);
            const auto& rect = node.rect;
            if (!node.visible || rect.x0 - ox >= 1024 || rect.y0 - oy >= 768) return;
            if (node.element->kind == model::UiKind::Box && !node.element->look.image &&
                !node.children.empty()) {
                for (const int child : node.children) self(self, child);
            } else {
                include(rect);
            }
        };
        visit(visit, c);
    }
    if (any) {
        const float shift_x = max_x > layout_width_ ? std::max(layout_width_ - max_x, -min_x) : 0.0f;
        const float shift_y = max_y > layout_height_ ? std::max(layout_height_ - max_y, -min_y) : 0.0f;
        if (shift_x != 0.0f || shift_y != 0.0f) {
            for (const int c : p.node(0).children) {
                const render::UiRect& r = p.node(c).rect;
                p.set_rect(c, {r.x0 + shift_x, r.y0 + shift_y, r.x1 + shift_x, r.y1 + shift_y});
            }
        }
    }
}

void ScriptUi::update_dialogs(const HudInput& input, std::vector<ScriptUiEvent>& out) {
    dialog_order_.clear();
    over_dialog_ = false;
    dialog_time_ += 1.0 / 60.0;
    if (!view_ || !dialog_loader_) {
        dialog_held_ = 0;
        dialog_held_node_ = -1;
        return;
    }
    const UiPlacement at{0, 0, scale_};
    std::uint32_t top = 0;
    Panel::Hit top_hit;
    for (const Widget& w : view_->widgets) {
        if (w.kind != WidgetKind::Dialog || !w.visible) {
            continue;
        }
        Dialog& d = dialogs_[w.id];
        if (d.path != w.icon) {
            d = {};
            d.path = w.icon;
            if (auto file = dialog_loader_(w.icon)) {
                d.x = static_cast<float>(file->root.x.value_or(0));
                d.y = static_cast<float>(file->root.y.value_or(0));
                // Mission instructions often span several lines without an explicit singleline flag.
                const auto wrap_text = [](auto& visit, model::UiElement& element) -> void {
                    if (element.kind == model::UiKind::Text && !element.look.single_line.has_value()) {
                        element.look.single_line = false;
                    }
                    for (auto& child : element.children) visit(visit, child);
                };
                wrap_text(wrap_text, file->root);
                d.panel = std::make_unique<Panel>(std::move(*file), *resources_);
                for (const int c : d.panel->node(0).children) {
                    d.home.push_back(d.panel->node(c).rect);
                }
                for (int i = 1; i < static_cast<int>(d.panel->size()); ++i) {
                    d.ids.emplace(lower_ascii(d.panel->id(i)), i);
                }
            }
        }
        if (!d.panel) {
            continue;
        }
        apply_dialog(d, w);
        d.panel->set_hover({});
        d.panel->set_held({});
        dialog_order_.push_back(w.id);
        if (input.mouse_x >= 0) {
            if (const Panel::Hit hit = d.panel->pick(input.mouse_x, input.mouse_y, at)) {
                const model::UiKind kind = d.panel->node(hit.node).element->kind;
                if (kind != model::UiKind::Dialog && kind != model::UiKind::Box) {
                    top = w.id;
                    top_hit = hit;
                }
            }
        }
    }
    if (top != 0) {
        over_dialog_ = true;
        Panel& p = *dialogs_[top].panel;
        p.set_hover(top_hit);
        const Panel::Node& n = p.node(top_hit.node);
        if (!n.element->tooltip.empty()) {
            tooltip_ = text(n.element->tooltip);
        }
        const bool button = n.enabled && (n.element->kind == model::UiKind::Button ||
                                          n.element->kind == model::UiKind::ToggleButton);
        if (button && input.left_pressed) {
            dialog_held_ = top;
            dialog_held_node_ = top_hit.node;
            // Legacy push buttons start continuous actions. The callback must be able to
            // poll the held mouse button immediately and again from later mission timers.
            if (n.element->kind == model::UiKind::Button) {
                out.push_back({top, model::UiInputKind::Click, top_hit.node});
            }
        }
        if (dialog_held_ == top && dialog_held_node_ == top_hit.node) {
            p.set_held(top_hit);
            if (!input.left_down && n.element->kind == model::UiKind::ToggleButton) {
                out.push_back({top, model::UiInputKind::Click, top_hit.node});
            }
        }
    }
    // Keep the release out of the world even if a press closed the dialog.
    over_dialog_ = over_dialog_ || dialog_held_ != 0;
    if (!input.left_down) {
        dialog_held_ = 0;
        dialog_held_node_ = -1;
    }
}

void ScriptUi::draw_dialogs(render::UiDrawList& list) const {
    const UiPlacement at{0, 0, scale_};
    const render::UiRect clip{0, 0, layout_width_ * scale_, layout_height_ * scale_};
    for (const std::uint32_t id : dialog_order_) {
        dialogs_.at(id).panel->draw(list, at, clip, dialog_time_);
    }
}

void ScriptUi::draw(render::UiDrawList& list) const {
    draw_dialogs(list);
    for (const int l : labels_) {
        draw_node(list, l);
    }
    for (const int p : panels_) {
        if (p != fullscreen_) {
            draw_node(list, p);
        }
    }
    if (fullscreen_ >= 0) {
        draw_box(list, {0, 0, layout_width_, layout_height_}, kBackdrop);
        draw_node(list, fullscreen_);
    }
    if (tooltip_.empty() || mouse_x_ < 0 || hover_.node < 0 || held_widget_ != 0) {
        return;
    }
    // Beside the pointer, wrapped, kept on screen.
    render::UiTextStyle st = style(kText);
    st.single_line = false;
    st.valign = model::UiVAlign::Top;
    const float wrap = kTooltipWidth * scale_;
    const float one = render::text_width(tooltip_, st);
    const float w = std::min(one, wrap);
    // A measure of the lines the text takes (a little over, for the words that wrap).
    const float lines = std::ceil(one / std::max(wrap, 1.0f) * 1.15f) +
                        static_cast<float>(std::count(tooltip_.begin(), tooltip_.end(), '\n'));
    const float h = std::max(1.0f, lines) * line_height() * scale_;
    const float pad = 4 * scale_;
    float x = mouse_x_ + 14 * scale_, y = mouse_y_ + 18 * scale_;
    x = std::min(x, layout_width_ * scale_ - w - 2 * pad);
    if (y + h + 2 * pad > layout_height_ * scale_) {
        y = mouse_y_ - h - 2 * pad - 4 * scale_;
    }
    const UiRect box{x, y, x + w + 2 * pad, y + h + 2 * pad};
    draw_box(list, {box.x0 / scale_, box.y0 / scale_, box.x1 / scale_, box.y1 / scale_}, kTooltip, kBorder);
    const UiRect inner{box.x0 + pad, box.y0 + pad, box.x0 + pad + w + 1, box.y1};
    render::draw_text(list, tooltip_, inner, st, {-1e6f, -1e6f, 1e6f, 1e6f});
}

} // namespace oe::ui
