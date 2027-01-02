#include "oe/ui/panel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace oe::ui {
namespace {

using model::UiKind;
using model::UiState;
using render::UiRect;

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal_ci(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

int int_attribute(const model::UiElement& e, std::string_view key, int fallback) {
    if (const std::string* v = e.attribute(key)) {
        char* end = nullptr;
        const long n = std::strtol(v->c_str(), &end, 10);
        if (end != v->c_str()) {
            return static_cast<int>(std::clamp(n, -100000L, 100000L));
        }
    }
    return fallback;
}

UiRect offset(const UiRect& r, float dx, float dy) {
    return {r.x0 + dx, r.y0 + dy, r.x1 + dx, r.y1 + dy};
}

UiRect to_screen(const UiRect& r, const UiPlacement& at) {
    return {at.sx(r.x0), at.sy(r.y0), at.sx(r.x1), at.sy(r.y1)};
}

const model::UiLook* state_look(const model::UiElement& e, UiState s) {
    const auto& l = e.states[static_cast<std::size_t>(s)];
    return l ? &*l : nullptr;
}

constexpr float kBlinkPeriod = 0.5f; // seconds per colour (likely; not measured)

} // namespace

bool UiImage::opaque_at(int x, int y) const {
    if (width <= 0 || height <= 0) {
        return true;
    }
    x = ((x % width) + width) % width; // pictures repeat past their size, as drawn
    y = ((y % height) + height) % height;
    if (alpha.empty()) {
        return true;
    }
    return alpha[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] > 16;
}

void UiImage::set_alpha_from_rgba(const std::uint8_t* rgba, int w, int h) {
    width = w;
    height = h;
    alpha.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 255);
    opaque_x0 = w;
    opaque_y0 = h;
    opaque_x1 = 0;
    opaque_y1 = 0;
    bool all_opaque = true;
    int left = w, right = 0, solid = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
            const std::uint8_t a = rgba[i * 4 + 3];
            alpha[i] = a;
            all_opaque = all_opaque && a == 255;
            if (w == 256 && h == 256 && a == 255) {
                left = std::min(left, x);
                right = std::max(right, x + 1);
                ++solid;
            }
            if (a > 16) {
                opaque_x0 = std::min(opaque_x0, x);
                opaque_y0 = std::min(opaque_y0, y);
                opaque_x1 = std::max(opaque_x1, x + 1);
                opaque_y1 = std::max(opaque_y1, y + 1);
            }
        }
    }
    black_margins = all_opaque && w == 256 && h == 256;
    map_inset = {};
    // Only trust complete columns with translucent margins on both sides.
    if (opaque_x0 == 0 && opaque_y0 == 0 && opaque_x1 == 210 && opaque_y1 == 150 &&
        left > 0 && right < 210 && left < right && solid == (right - left) * 150) {
        map_inset = {static_cast<float>(left), 0, static_cast<float>(right), 150};
    }
    for (int y = 0; y < h && black_margins; ++y) {
        for (int x = y < 150 ? 210 : 0; x < w && black_margins; ++x) {
            const std::uint8_t* p = rgba + (static_cast<std::size_t>(y) * 256 + static_cast<std::size_t>(x)) * 4;
            black_margins = p[0] <= 8 && p[1] <= 8 && p[2] <= 8;
        }
    }
    if (all_opaque) {
        alpha.clear();
    }
    if (opaque_x1 <= opaque_x0) {
        opaque_x0 = opaque_y0 = opaque_x1 = opaque_y1 = 0;
    }
}

Panel::Panel(model::UiDialog dialog, UiResources& resources)
    : dialog_(std::make_unique<model::UiDialog>(std::move(dialog))), resources_(&resources) {
    nodes_.reserve(256);
    const auto& root = dialog_->root;
    const UiRect screen{0, 0, 1024, 768};
    add(root, -1, screen);
    // The dialog's own position is where the game puts it; the panel is placed
    // by whoever shows it, so the root starts at the panel's origin.
    set_rect(0, {0, 0, nodes_[0].rect.width(), nodes_[0].rect.height()});
}

int Panel::add(const model::UiElement& e, int parent, const UiRect& parent_rect) {
    const int index = static_cast<int>(nodes_.size());
    nodes_.emplace_back();
    nodes_.back().element = &e;
    nodes_.back().parent = parent;

    // Size: given, else the picture's, else the parent's.
    float w = parent_rect.width(), h = parent_rect.height();
    const model::UiLook* normal = state_look(e, UiState::Normal);
    const std::string* image = e.look.image ? &*e.look.image : (normal && normal->image ? &*normal->image : nullptr);
    if (image && (!e.width || !e.height)) {
        if (const UiImage* img = resources_->image(*image)) {
            w = static_cast<float>(img->width);
            h = static_cast<float>(img->height);
        }
    }
    if (e.width) {
        w = static_cast<float>(*e.width);
    }
    if (e.height) {
        h = static_cast<float>(*e.height);
    }
    const float x = parent_rect.x0 + static_cast<float>(e.x.value_or(0));
    const float y = parent_rect.y0 + static_cast<float>(e.y.value_or(0));
    const UiRect r{x, y, x + std::max(w, 0.0f), y + std::max(h, 0.0f)};
    nodes_[static_cast<std::size_t>(index)].rect = r;
    if (e.kind == UiKind::Style) {
        nodes_[static_cast<std::size_t>(index)].visible = false;
    }

    std::vector<int> kids;
    kids.reserve(e.children.size());
    for (const auto& c : e.children) {
        kids.push_back(add(c, index, r));
    }
    nodes_[static_cast<std::size_t>(index)].children = std::move(kids);
    return index;
}

int Panel::find(std::string_view path) const {
    if (nodes_.empty()) {
        return -1;
    }
    if (path.find('/') == std::string_view::npos) {
        for (std::size_t i = 0; i < nodes_.size(); ++i) {
            if (equal_ci(nodes_[i].element->id, path)) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
    int at = 0;
    while (at >= 0 && !path.empty()) {
        const std::size_t slash = path.find('/');
        const std::string_view part = path.substr(0, slash);
        int next = -1;
        for (const int c : nodes_[static_cast<std::size_t>(at)].children) {
            if (equal_ci(nodes_[static_cast<std::size_t>(c)].element->id, part)) {
                next = c;
                break;
            }
        }
        at = next;
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
    }
    return at;
}

const std::string& Panel::id(int i) const {
    static const std::string none;
    return i < 0 || static_cast<std::size_t>(i) >= nodes_.size() ? none : nodes_[static_cast<std::size_t>(i)].element->id;
}

void Panel::set_visible(int i, bool v) {
    if (i >= 0) {
        node(i).visible = v;
    }
}

void Panel::set_text(int i, std::string text) {
    if (i >= 0) {
        node(i).text = std::move(text);
    }
}

bool Panel::text_style(int i, float scale, render::UiTextStyle& out) const {
    if (i < 0 || !resources_) {
        return false;
    }
    const Look l = look(node(i), state_of(i, false, false), nullptr);
    const render::UiFont* font = l.font ? resources_->font(*l.font) : nullptr;
    if (!font) {
        return false;
    }
    out.font = font;
    out.scale = l.text_scale * scale;
    out.char_spacing = l.char_spacing;
    out.line_spacing = l.line_spacing;
    out.color = l.text_color.packed();
    out.halign = l.halign;
    out.valign = l.valign;
    out.single_line = true;
    return true;
}

void Panel::set_rect(int i, const UiRect& r) {
    if (i < 0) {
        return;
    }
    const UiRect old = node(i).rect;
    const float dx = r.x0 - old.x0, dy = r.y0 - old.y0;
    node(i).rect = r;
    // Children keep their place relative to the node.
    move_children(i, dx, dy);
}

void Panel::move_children(int i, float dx, float dy) {
    for (const int c : node(i).children) {
        node(c).rect = offset(node(c).rect, dx, dy);
        move_children(c, dx, dy);
    }
}

UiRect Panel::opaque_rect(int i) const {
    const Node& n = node(i);
    const model::UiLook* normal = state_look(*n.element, UiState::Normal);
    const std::string* path = n.image ? &*n.image
                              : n.element->look.image ? &*n.element->look.image
                              : normal && normal->image ? &*normal->image
                                                        : nullptr;
    if (!path) {
        return n.rect;
    }
    const UiImage* img = resources_->image(*path);
    if (!img || img->opaque_x1 <= img->opaque_x0) {
        return n.rect;
    }
    const UiRect r{n.rect.x0 + static_cast<float>(img->opaque_x0), n.rect.y0 + static_cast<float>(img->opaque_y0),
                   n.rect.x0 + static_cast<float>(img->opaque_x1), n.rect.y0 + static_cast<float>(img->opaque_y1)};
    return r.intersect(n.rect);
}

UiState Panel::state_of(int i, bool hovered, bool held) const {
    const Node& n = node(i);
    const auto& e = *n.element;
    const bool toggle = e.kind == UiKind::ToggleButton;
    if (!n.enabled && state_look(e, UiState::Disabled)) {
        return UiState::Disabled;
    }
    if (toggle && n.checked && state_look(e, UiState::Checked)) {
        return UiState::Checked;
    }
    if (n.force_pressed || (held && hovered)) {
        return UiState::Pressed;
    }
    if (hovered && n.enabled) {
        return UiState::Highlighted;
    }
    if (toggle && !n.checked && state_look(e, UiState::Unchecked)) {
        return UiState::Unchecked;
    }
    return UiState::Normal;
}

Panel::Look Panel::look(const Node& n, UiState state, const std::string* image_override) const {
    Look out;
    // A button that says nothing about alignment centres its text (the navigator's group
    // numbers in the original); other elements start at the top left.
    if (n.element->kind == UiKind::Button || n.element->kind == UiKind::ToggleButton) {
        out.halign = model::UiHAlign::Center;
        out.valign = model::UiVAlign::Center;
    }
    auto apply = [&out](const model::UiLook& l) {
        if (l.image) {
            out.image = &*l.image;
        }
        if (l.image_color) {
            out.image_color = *l.image_color;
        }
        if (l.image_width) {
            out.image_width = l.image_width;
        }
        if (l.image_height) {
            out.image_height = l.image_height;
        }
        if (l.text) {
            out.text = &*l.text;
        }
        if (l.font) {
            out.font = &*l.font;
        }
        if (l.text_color) {
            out.text_color = *l.text_color;
        }
        if (l.blink_color) {
            out.blink_color = l.blink_color;
        }
        if (l.text_scale) {
            out.text_scale = *l.text_scale;
        }
        if (l.halign) {
            out.halign = *l.halign;
        }
        if (l.valign) {
            out.valign = *l.valign;
        }
        out.margin_left = l.margin_left.value_or(out.margin_left);
        out.margin_top = l.margin_top.value_or(out.margin_top);
        out.margin_right = l.margin_right.value_or(out.margin_right);
        out.margin_bottom = l.margin_bottom.value_or(out.margin_bottom);
        if (l.char_spacing) {
            out.char_spacing = *l.char_spacing;
        }
        if (l.line_spacing) {
            out.line_spacing = *l.line_spacing;
        }
        if (l.single_line) {
            out.single_line = *l.single_line;
        }
    };
    const auto& e = *n.element;
    apply(e.look);
    // A state without its own look falls back: pressed -> highlighted -> normal,
    // checked -> pressed, disabled -> normal.
    UiState chain[2] = {UiState::Count, UiState::Count};
    switch (state) {
    case UiState::Pressed:
        chain[0] = UiState::Pressed;
        chain[1] = UiState::Highlighted;
        break;
    case UiState::Checked:
        chain[0] = UiState::Checked;
        chain[1] = UiState::Pressed;
        break;
    case UiState::Highlighted:
    case UiState::Disabled:
    case UiState::Unchecked:
        chain[0] = state;
        break;
    default:
        break;
    }
    if (const model::UiLook* l = state_look(e, UiState::Normal)) {
        apply(*l);
    }
    for (const UiState s : chain) {
        if (s == UiState::Count) {
            break;
        }
        if (const model::UiLook* l = state_look(e, s)) {
            apply(*l);
            break;
        }
    }
    if (image_override) {
        out.image = image_override;
    } else if (n.image) {
        out.image = &*n.image;
    }
    if (n.image_color) {
        out.image_color = *n.image_color;
    }
    if (n.image_width) {
        out.image_width = n.image_width;
    }
    if (n.image_height) {
        out.image_height = n.image_height;
    }
    if (n.text) {
        out.text = &*n.text;
    }
    if (n.text_color) {
        out.text_color = *n.text_color;
    }
    return out;
}

void Panel::draw(render::UiDrawList& list, const UiPlacement& at, const UiRect& clip, double time) const {
    if (!nodes_.empty()) {
        draw_node(list, 0, at, clip, time, 0, 0, nullptr, false, false);
    }
}

void Panel::draw_node(render::UiDrawList& list, int i, const UiPlacement& at, const UiRect& clip, double time,
                      float dx, float dy, const UiListItem* item, bool item_hovered, bool item_held) const {
    const Node& n = node(i);
    const auto& e = *n.element;
    if (!n.visible || e.kind == UiKind::Style || e.kind == UiKind::ItemTemplate) {
        return;
    }
    if (item) {
        for (const auto& h : item->hidden) {
            if (equal_ci(h, e.id)) {
                return;
            }
        }
    }
    const UiRect layout = offset(n.rect, dx, dy);
    const UiRect screen = to_screen(layout, at);

    // State and look.
    bool hovered = false, held = false;
    const std::string* image_override = nullptr;
    const std::string* item_text = nullptr; // a row's own text for this element
    if (item) {
        hovered = item_hovered;
        held = item_held;
        if (equal_ci(e.id, item->button_id)) {
            const UiState s = !item->enabled ? UiState::Disabled
                              : held && hovered ? UiState::Pressed
                              : hovered         ? UiState::Highlighted
                                                : UiState::Normal;
            const std::string& img = item->button_images[std::min<std::size_t>(static_cast<std::size_t>(s), 3)];
            image_override = img.empty() ? &item->button_images[0] : &img;
        }
        for (const auto& [id, t] : item->texts) {
            if (equal_ci(id, e.id)) {
                item_text = &t;
            }
        }
    } else {
        hovered = hover_.node == i && hover_.item < 0;
        held = held_.node == i && held_.item < 0;
    }
    const UiState state = state_of(i, hovered, held && hovered);
    Look l = look(n, state, image_override);

    // Picture.
    if (n.preview_texture) {
        list.quad(screen, {0, 0, 1, 1}, n.preview_texture, 0xffffffffu, clip);
    } else if (l.image && !l.image->empty()) {
        const UiImage* img = resources_->image(*l.image);
        std::uint32_t color = l.image_color.packed();
        const bool blink = n.blink || (item && item->blink && image_override);
        if (blink && std::fmod(time, 2.0 * kBlinkPeriod) >= kBlinkPeriod) {
            color = (color & 0x00ffffffu) | ((color >> 25) << 24); // half as opaque
        }
        if (img && img->width > 0 && img->height > 0) {
            const float tw = static_cast<float>(img->width), th = static_cast<float>(img->height);
            UiRect uv;
            bool repeat = false;
            if (l.image_width || l.image_height) {
                const float iw = static_cast<float>(l.image_width.value_or(img->width));
                const float ih = static_cast<float>(l.image_height.value_or(img->height));
                const float x = static_cast<float>(n.image_x), y = static_cast<float>(n.image_y);
                uv = {x / tw, y / th, (x + iw) / tw, (y + ih) / th};
                repeat = iw > tw || ih > th;
            } else {
                uv = {0, 0, layout.width() / tw, layout.height() / th};
                repeat = uv.x1 > 1.0f || uv.y1 > 1.0f;
            }
            const auto first = list.vertices.size();
            list.quad(screen, uv, img->texture, color, clip, repeat);
            if (n.image_rotation != 0 && list.vertices.size() > first) {
                const float cx = (screen.x0 + screen.x1) * 0.5f, cy = (screen.y0 + screen.y1) * 0.5f;
                const float c = std::cos(n.image_rotation), s = std::sin(n.image_rotation);
                for (auto k = first; k < list.vertices.size(); ++k) {
                    auto& v = list.vertices[k];
                    const float x = v.x - cx, y = v.y - cy;
                    v.x = cx + c * x - s * y;
                    v.y = cy + s * x + c * y;
                }
            }
        }
    }

    // Text.
    const std::string* text = item_text ? item_text : l.text;
    if (text && !text->empty() && l.font) {
        if (const render::UiFont* font = resources_->font(*l.font)) {
            const std::string& shown = resources_->strings().text(*text);
            std::uint32_t color = l.text_color.packed();
            if (n.blink && l.blink_color && std::fmod(time, 2.0 * kBlinkPeriod) >= kBlinkPeriod) {
                color = l.blink_color->packed();
            }
            render::UiTextStyle style;
            style.font = font;
            style.scale = l.text_scale * at.scale;
            style.char_spacing = l.char_spacing;
            style.line_spacing = l.line_spacing;
            style.color = color;
            style.halign = l.halign;
            style.valign = l.valign;
            style.single_line = l.single_line;
            const UiRect box{screen.x0 + static_cast<float>(l.margin_left) * at.scale,
                             screen.y0 + static_cast<float>(l.margin_top) * at.scale,
                             screen.x1 - static_cast<float>(l.margin_right) * at.scale,
                             screen.y1 - static_cast<float>(l.margin_bottom) * at.scale};
            render::draw_text(list, shown, box, style, clip.intersect(screen));
        }
    }

    // Children, back to front.
    const UiRect child_clip = e.clip_children ? clip.intersect(screen) : clip;
    if (e.kind == UiKind::ItemList) {
        // Buttons of the list (prev, next) and anything else that is not the template.
        for (auto it = n.children.rbegin(); it != n.children.rend(); ++it) {
            draw_node(list, *it, at, clip, time, dx, dy, item, item_hovered, item_held);
        }
        draw_list(list, i, at, clip, time);
        return;
    }
    for (auto it = n.children.rbegin(); it != n.children.rend(); ++it) {
        draw_node(list, *it, at, child_clip, time, dx, dy, item, item_hovered, item_held);
    }
    if (list.debug_buttons && e.pickable && n.enabled && (!item || item->enabled) &&
        (e.kind == UiKind::Button || e.kind == UiKind::ToggleButton ||
         e.kind == UiKind::ListPrev || e.kind == UiKind::ListNext)) {
        list.button_outline(screen, clip, hovered);
    }
}

int Panel::list_template(int list) const {
    for (const int c : node(list).children) {
        if (node(c).element->kind == UiKind::ItemTemplate) {
            return c;
        }
    }
    return -1;
}

float Panel::list_row_height(int list) const {
    return static_cast<float>(std::max(1, int_attribute(*node(list).element, "elementHeight", 32)));
}

float Panel::list_top(int list) const {
    return static_cast<float>(int_attribute(*node(list).element, "contentTopEdge", 0));
}

int Panel::list_rows(int list) const {
    return std::max(0, int_attribute(*node(list).element, "numDisplayElements", 1));
}

void Panel::scroll_list(int list, int delta, bool pages) {
    if (list < 0) return;
    auto& n = node(list);
    const int rows = std::max(1, list_rows(list));
    const int last = std::max(0, static_cast<int>(n.items.size()) - rows);
    const int step = pages ? std::min(rows, last) : 1;
    n.first_item = std::clamp(n.first_item + delta * step, 0, last);
}

void Panel::draw_list(render::UiDrawList& list, int i, const UiPlacement& at, const UiRect& clip,
                      double time) const {
    const Node& n = node(i);
    const int tmpl = list_template(i);
    if (tmpl < 0) {
        return;
    }
    const float row_h = list_row_height(i);
    const int rows = list_rows(i);
    const float top = list_top(i);
    for (int r = 0; r < rows; ++r) {
        const int item = n.first_item + r;
        if (item < 0 || item >= static_cast<int>(n.items.size())) {
            break;
        }
        const float dy = top + static_cast<float>(r) * row_h;
        const bool hovered = hover_.node == i && hover_.item == item;
        const bool held = held_.node == i && held_.item == item;
        const Node& t = node(tmpl);
        for (auto it = t.children.rbegin(); it != t.children.rend(); ++it) {
            draw_node(list, *it, at, clip, time, 0, dy, &n.items[static_cast<std::size_t>(item)], hovered, held);
        }
    }
}

Panel::Hit Panel::pick(float x, float y, const UiPlacement& at) const {
    Hit out;
    if (nodes_.empty() || at.scale <= 0) {
        return out;
    }
    pick_node(0, (x - at.x) / at.scale, (y - at.y) / at.scale, 0, 0, nullptr, out);
    return out;
}

void Panel::pick_node(int i, float lx, float ly, float dx, float dy, const UiListItem* item, Hit& out) const {
    if (out) {
        return;
    }
    const Node& n = node(i);
    const auto& e = *n.element;
    if (!n.visible || e.kind == UiKind::Style || e.kind == UiKind::ItemTemplate) {
        return;
    }
    if (item) {
        for (const auto& h : item->hidden) {
            if (equal_ci(h, e.id)) {
                return;
            }
        }
    }
    const UiRect r = offset(n.rect, dx, dy);
    const bool inside = r.contains(lx, ly);
    if (e.clip_children && !inside) {
        return; // children are cut at this element's edges, as drawing cuts them
    }
    // Front to back: children first.
    if (e.kind == UiKind::ItemList) {
        for (const int c : n.children) {
            pick_node(c, lx, ly, dx, dy, item, out);
            if (out) {
                return;
            }
        }
        const int tmpl = list_template(i);
        if (tmpl >= 0 && inside) {
            const float row_h = list_row_height(i);
            const float top = r.y0 + list_top(i);
            const int row = static_cast<int>(std::floor((ly - top) / row_h));
            const int index = n.first_item + row;
            if (row >= 0 && row < list_rows(i) && index >= 0 && index < static_cast<int>(n.items.size())) {
                Hit sub;
                for (const int c : node(tmpl).children) {
                    pick_node(c, lx, ly, 0, list_top(i) + static_cast<float>(row) * row_h,
                              &n.items[static_cast<std::size_t>(index)], sub);
                    if (sub) {
                        out = {i, index, sub.node};
                        return;
                    }
                }
            }
        }
    } else {
        for (const int c : n.children) {
            pick_node(c, lx, ly, dx, dy, item, out);
            if (out) {
                return;
            }
        }
    }
    if (!inside || !e.pickable) {
        return;
    }
    switch (e.kind) {
    case UiKind::Button:
    case UiKind::ToggleButton:
    case UiKind::ListPrev:
    case UiKind::ListNext:
    case UiKind::Text:
    case UiKind::BlinkText:
    case UiKind::ScrollText:
    case UiKind::Slider:
        out.node = i;
        return;
    case UiKind::Bitmap: {
        Look l = look(n, UiState::Normal, nullptr);
        if (!l.image) {
            out.node = i;
            return;
        }
        const UiImage* img = resources_->image(*l.image);
        if (!img) {
            return;
        }
        int tx = static_cast<int>(lx - r.x0), ty = static_cast<int>(ly - r.y0);
        if (l.image_width || l.image_height) {
            tx = static_cast<int>((lx - r.x0) / std::max(r.width(), 1.0f) *
                                  static_cast<float>(l.image_width.value_or(img->width)));
            ty = static_cast<int>((ly - r.y0) / std::max(r.height(), 1.0f) *
                                  static_cast<float>(l.image_height.value_or(img->height)));
        }
        if (img->opaque_at(tx + n.image_x, ty + n.image_y)) {
            out.node = i;
        }
        return;
    }
    default:
        return;
    }
}

} // namespace oe::ui
