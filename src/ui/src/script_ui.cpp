#include "oe/ui/script_ui.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::ui {
namespace {

using model::UiHAlign;
using model::Widget;
using model::WidgetKind;
using render::UiRect;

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
constexpr float kImageMax = 256; // an image without a size is cut to this
constexpr float kTooltipWidth = 260;

constexpr std::uint32_t rgba(int r, int g, int b, int a = 255) {
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) |
           (static_cast<std::uint32_t>(b) << 16) | (static_cast<std::uint32_t>(a) << 24);
}

constexpr std::uint32_t kPanel = rgba(16, 19, 24, 218);
constexpr std::uint32_t kBorder = rgba(130, 136, 148, 170);
constexpr std::uint32_t kTitle = rgba(44, 52, 68, 235);
constexpr std::uint32_t kText = rgba(232, 232, 232);
constexpr std::uint32_t kDim = rgba(130, 130, 134);
constexpr std::uint32_t kButton = rgba(50, 58, 72);
constexpr std::uint32_t kButtonOver = rgba(76, 86, 106);
constexpr std::uint32_t kButtonDown = rgba(30, 36, 48);
constexpr std::uint32_t kButtonOff = rgba(36, 40, 46);
constexpr std::uint32_t kList = rgba(0, 0, 0, 130);
constexpr std::uint32_t kRowOver = rgba(70, 76, 92, 190);
constexpr std::uint32_t kRowPicked = rgba(56, 92, 156, 220);
constexpr std::uint32_t kBarBack = rgba(0, 0, 0, 170);
constexpr std::uint32_t kBarFill = rgba(96, 170, 84);
constexpr std::uint32_t kTooltip = rgba(4, 6, 8, 240);

const char* const kFont = "mod:Fonts/arial_8_bold";
const char* const kTitleFont = "mod:Fonts/arial_10_bold";
constexpr float kSpacing = -6.0f;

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
    render::UiTextStyle s;
    s.font = resources_->font(title ? kTitleFont : kFont);
    s.scale = scale_;
    s.char_spacing = kSpacing;
    s.color = color;
    s.valign = model::UiVAlign::Center;
    return s;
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
    case WidgetKind::Panel:
    case WidgetKind::Column: {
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
    if (w.kind == WidgetKind::Panel) {
        x += kPad;
        y += kPad + (w.text.empty() ? 0.0f : line_height() + 6);
    }
    for (const int c : n.children) {
        const Node& k = nodes_[static_cast<std::size_t>(c)];
        place(c, x, y);
        if (w.kind == WidgetKind::Row) {
            x += k.width + kGap;
        } else {
            y += k.height + kGap;
        }
    }
}

void ScriptUi::layout(float width, float height) {
    nodes_.clear();
    panels_.clear();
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
        } else if (w.kind != WidgetKind::Panel) {
            continue;
        }
        const int i = static_cast<int>(nodes_.size());
        Node n;
        n.widget = &w;
        n.parent = parent;
        n.enabled = w.enabled && (parent < 0 || nodes_[static_cast<std::size_t>(parent)].enabled);
        if (w.kind == WidgetKind::Button && !w.icon.empty()) {
            const std::string base = "mod:UI/Game/Icons/Commands/" + w.icon;
            n.icons = {base + "_normal.dds", base + "_over.dds", base + "_mousedown.dds", base + "_disable.dds"};
        } else if (w.kind == WidgetKind::Image) {
            n.icons[0] = w.icon.empty() ? std::string() : with_device(w.icon);
        } else if (w.kind == WidgetKind::Checkbox) {
            n.icons = {"base:UI/check_off.tga", "base:UI/check_on.tga", {}, {}};
        }
        index.emplace(w.id, i);
        nodes_.push_back(std::move(n));
        if (parent >= 0) {
            nodes_[static_cast<std::size_t>(parent)].children.push_back(i);
        } else {
            panels_.push_back(i);
        }
    }
    for (const int p : panels_) {
        measure(p);
    }
    // How far the stack of panels without an offset on each anchor has grown.
    std::array<float, model::kUiAnchorCount> used{};
    std::array<float, model::kUiAnchorCount> total{};
    for (const int p : panels_) {
        const Node& n = nodes_[static_cast<std::size_t>(p)];
        const auto a = static_cast<std::size_t>(n.widget->anchor);
        if (n.widget->x == 0 && n.widget->y == 0) {
            total[a] += n.height + kPanelGap;
        }
    }
    for (const int p : panels_) {
        const Node& n = nodes_[static_cast<std::size_t>(p)];
        const Widget& w = *n.widget;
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
    // Panels made later are on top.
    for (auto it = panels_.rbegin(); it != panels_.rend(); ++it) {
        if (!nodes_[static_cast<std::size_t>(*it)].rect.contains(x, y)) {
            continue;
        }
        Hit hit{*it, -1, 0};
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
    return {};
}

void ScriptUi::update(const std::shared_ptr<const model::ScriptUiView>& view, const HudInput& input, float wheel,
                      float width, float height, float scale, std::vector<ScriptUiEvent>& out) {
    const float lw = scale > 0 ? width / scale : width, lh = scale > 0 ? height / scale : height;
    const bool relayout = view != view_ || lw != layout_width_ || lh != layout_height_;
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
    if (nodes_.empty()) {
        held_widget_ = 0;
        return;
    }
    const float x = input.mouse_x / scale_, y = input.mouse_y / scale_;
    hover_ = input.mouse_x >= 0 ? pick(x, y) : Hit{};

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

    // A press holds an element; letting go over the same one does it.
    if (input.left_pressed && hover_.node >= 0) {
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
            if (held_.arrow != 0) {
                int& first = scroll_[w.id];
                first = first_row(n) + held_.arrow;
                first = first_row(n);
            } else if (n.enabled && w.kind == WidgetKind::Button) {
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
    captures_ = hover_.node >= 0 || held_widget_ != 0;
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
    const UiRect screen{-1e6f, -1e6f, 1e6f, 1e6f};
    const UiRect s = to_screen(r);
    list.quad(s, {0, 0, 1, 1}, 0, color, screen);
    if (border != 0) {
        const float t = std::max(1.0f, std::round(scale_));
        list.quad({s.x0, s.y0, s.x1, s.y0 + t}, {0, 0, 1, 1}, 0, border, screen);
        list.quad({s.x0, s.y1 - t, s.x1, s.y1}, {0, 0, 1, 1}, 0, border, screen);
        list.quad({s.x0, s.y0 + t, s.x0 + t, s.y1 - t}, {0, 0, 1, 1}, 0, border, screen);
        list.quad({s.x1 - t, s.y0 + t, s.x1, s.y1 - t}, {0, 0, 1, 1}, 0, border, screen);
    }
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
    case WidgetKind::Panel:
        draw_box(list, r, kPanel, kBorder);
        if (!w.text.empty()) {
            const UiRect title{r.x0 + 1, r.y0 + 1, r.x1 - 1, r.y0 + line_height() + 7};
            draw_box(list, title, kTitle);
            draw_label(list, text(w.text), {r.x0 + kPad, title.y0, r.x1 - kPad, title.y1}, color, UiHAlign::Left,
                       true);
        }
        break;
    case WidgetKind::Row:
    case WidgetKind::Column:
        break;
    case WidgetKind::Label:
        draw_label(list, text(w.text), r, color);
        break;
    case WidgetKind::Button: {
        const int state = !n.enabled ? 3 : held ? 2 : hovered ? 1 : 0;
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
        const float fill = (r.width() - 2) * std::clamp(w.value, 0.0f, 1.0f);
        if (fill > 0) {
            draw_box(list, {r.x0 + 1, r.y0 + 1, r.x0 + 1 + fill, r.y1 - 1}, kBarFill);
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
    for (const int c : n.children) {
        draw_node(list, c);
    }
}

void ScriptUi::draw(render::UiDrawList& list) const {
    for (const int p : panels_) {
        draw_node(list, p);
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
