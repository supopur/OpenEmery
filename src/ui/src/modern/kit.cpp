#include "oe/ui/modern/kit.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::ui::modern {
namespace {

constexpr float kAtlasW = kIconCell * kIconColumns, kAtlasH = kIconCell * kIconRows;
constexpr float kBar = 6; // width of a scroll bar

std::size_t before(std::string_view s, std::size_t at) {
    while (at > 0 && (static_cast<unsigned char>(s[--at]) & 0xc0) == 0x80) {
    }
    return at;
}
std::size_t after(std::string_view s, std::size_t at) {
    if (at < s.size()) {
        ++at;
        while (at < s.size() && (static_cast<unsigned char>(s[at]) & 0xc0) == 0x80) {
            ++at;
        }
    }
    return at;
}

} // namespace

void Kit::begin(Assets& assets, const Input& input, float width, float height, double time, float scale) {
    assets_ = &assets;
    input_ = &input;
    time_ = time;
    scale_ = std::max(0.1f, std::min(width / 1600.0f, height / 900.0f) * scale);
    width_ = width / scale_;
    height_ = height / scale_;
    list_.clear();
    clips_.assign(1, {0, 0, width, height});
    ids_.assign(1, 2166136261u);
    open_scrolls_.clear();
    blocked_ = 0;
    copied_.clear();
    tip_.clear();
    escape_ = key(Input::Escape);
    typing_ = field_ != 0;
    active_seen_ = right_seen_ = false;
    std::swap(last_order_, order_);
    order_.clear();
    focus_moved_ = false;
    if (input.left_pressed) {
        focus_shown_ = false;
        field_ = 0; // a click on a field takes it back below
    }
    if (last_order_.empty()) {
        return;
    }
    const auto it = std::ranges::find(last_order_, focus_, &Stop::id);
    const bool known = it != last_order_.end();
    const auto go = [&](const Stop& to) {
        focus_ = to.id;
        focus_shown_ = focus_moved_ = true;
        field_ = 0;
    };
    const auto walk = [&](int step) {
        const auto n = static_cast<int>(last_order_.size());
        const int at = known ? static_cast<int>(it - last_order_.begin()) : step > 0 ? -1 : n;
        go(last_order_[static_cast<std::size_t>((at + step + n) % n)]);
    };
    const int dy = typing_ && field_lines_ ? 0 : key(Input::Down) - key(Input::Up);
    const int dx = typing_ || dy != 0 ? 0 : key(Input::Right) - key(Input::Left);
    if (key(Input::Next) || key(Input::Previous)) {
        walk(key(Input::Previous) ? -1 : 1);
    } else if (dx == 0 && dy == 0) {
        return;
    } else if (!known) {
        walk(dx + dy);
    } else if (!focus_shown_ && !typing_) { // after the mouse: show first where the keyboard is
        go(*it);
    } else if (dy != 0 || !it->sideways) {
        if (const Stop* to = neighbour(*it, dx, dy)) {
            go(*to);
        } else if (dy != 0) {
            walk(dy);
        }
    }
}

const Kit::Stop* Kit::neighbour(const Stop& from, int dx, int dy) const {
    const auto gap = [](float a0, float a1, float b0, float b1) { return std::max({0.0f, b0 - a1, a0 - b1}); };
    const auto gap_x = [&](const Stop& s) { return gap(from.at.x0, from.at.x1, s.at.x0, s.at.x1); };
    const auto gap_y = [&](const Stop& s) { return gap(from.at.y0, from.at.y1, s.at.y0, s.at.y1); };
    const auto beyond = [&](const Stop& s) {
        return dx > 0   ? s.at.x0 >= from.at.x1 - 1
               : dx < 0 ? s.at.x1 <= from.at.x0 + 1
               : dy > 0 ? s.at.y0 >= from.at.y1 - 1
                        : s.at.y1 <= from.at.y0 + 1;
    };
    const auto nearest = [&](auto fits, auto distance) {
        const Stop* best = nullptr;
        for (const Stop& s : last_order_) {
            if (beyond(s) && fits(s) && (!best || distance(s) < distance(*best))) {
                best = &s;
            }
        }
        return best;
    };
    const auto centre_x = [&](const Stop& s) {
        return std::abs(s.at.x0 + s.at.x1 - from.at.x0 - from.at.x1);
    };
    if (from.scroll != 0) { // inside its list first, also to what is scrolled out of sight
        const auto mine = [&](const Stop& s) { return s.scroll == from.scroll; };
        if (dx != 0) {
            if (const Stop* to = nearest([&](const Stop& s) { return mine(s) && gap_y(s) <= 0; }, gap_x)) {
                return to;
            }
        } else if (const Stop* row = nearest(mine, gap_y)) {
            return nearest(
                [&](const Stop& s) { return mine(s) && s.at.y0 < row->at.y1 && s.at.y1 > row->at.y0; },
                [&](const Stop& s) { return std::pair(gap_x(s), centre_x(s)); });
        }
    }
    const auto other = [&](const Stop& s) { return s.seen && (from.scroll == 0 || s.scroll != from.scroll); };
    if (dx != 0) {
        return nearest(other, [&](const Stop& s) { return std::pair(gap_y(s), gap_x(s)); });
    }
    return nearest(other, [&](const Stop& s) { return gap_y(s) + gap_x(s) * 0.5f; });
}

void Kit::focus(std::string_view id, bool show) {
    focus_ = name(id);
    focus_shown_ = focus_shown_ || show;
    field_ = 0;
}

bool Kit::focus_within(const UiRect& r) const {
    if (!focus_shown_) {
        return false;
    }
    const auto it = std::ranges::find(last_order_, focus_, &Stop::id);
    return it != last_order_.end() &&
           pixels(r).contains((it->at.x0 + it->at.x1) * 0.5f, (it->at.y0 + it->at.y1) * 0.5f);
}

void Kit::end() {
    if (!tip_.empty() && active_ == 0) {
        const Text style{.size = 16, .face = Face::Strong};
        const float w = text_width(tip_, style) + 20, h = 26;
        float x = std::clamp((tip_at_.x0 + tip_at_.x1 - w) * 0.5f, 6.0f, std::max(6.0f, width_ - 6 - w));
        float y = tip_at_.y0 - h - 6;
        if (y < 4) {
            y = tip_at_.y1 + 6;
        }
        clips_.assign(1, pixels(screen()));
        fill({x, y, x + w, y + h}, color::kTip, 2);
        text({x + 10, y, x + w, y + h}, tip_, style);
    }
    // The widget held is gone, or the button came up outside the window.
    if (!input_->left_down || !active_seen_) {
        active_ = 0;
    }
    if (!input_->right_down || !right_seen_) {
        right_active_ = 0;
    }
    if (!typing_) {
        field_wanted_ = 0;
    }
    input_ = &none_;
}

UiRect Kit::pixels(const UiRect& r) const {
    return {std::round(r.x0 * scale_), std::round(r.y0 * scale_), std::round(r.x1 * scale_),
            std::round(r.y1 * scale_)};
}

void Kit::quad(const UiRect& p, float u0, float v0, float u1, float v1, std::uint32_t c) {
    list_.quad(p, {u0 / kAtlasW, v0 / kAtlasH, u1 / kAtlasW, v1 / kAtlasH}, assets_->icons(), c,
               clips_.back());
}

void Kit::fill(const UiRect& r, std::uint32_t c, float radius) {
    const UiRect p = pixels(r);
    if (p.empty()) {
        return;
    }
    const float k =
        std::min({std::round(radius * scale_), std::floor(p.width() / 2), std::floor(p.height() / 2)});
    constexpr float w0 = 12, w1 = 36; // inside the white block
    if (k < 1) {
        return quad(p, w0, w0, w1, w1, c);
    }
    quad({p.x0 + k, p.y0, p.x1 - k, p.y1}, w0, w0, w1, w1, c);
    quad({p.x0, p.y0 + k, p.x0 + k, p.y1 - k}, w0, w0, w1, w1, c);
    quad({p.x1 - k, p.y0 + k, p.x1, p.y1 - k}, w0, w0, w1, w1, c);
    // Quarters of the smaller circle, or of the bigger one for round things.
    const bool big = k > 16;
    const float x = big ? 64.0f : 96.0f, y = big ? 92.0f : 32.0f, e = big ? 28.0f : 16.0f;
    quad({p.x0, p.y0, p.x0 + k, p.y0 + k}, x - e, y - e, x, y, c);
    quad({p.x1 - k, p.y0, p.x1, p.y0 + k}, x, y - e, x + e, y, c);
    quad({p.x0, p.y1 - k, p.x0 + k, p.y1}, x - e, y, x, y + e, c);
    quad({p.x1 - k, p.y1 - k, p.x1, p.y1}, x, y, x + e, y + e, c);
}

void Kit::gradient(const UiRect& r, std::uint32_t from, std::uint32_t to, bool down) {
    // Cut nothing: gradients are page backgrounds. The colours go to the four corners the quad made.
    const auto first = list_.vertices.size();
    const std::uint32_t seen = (from >> 24) != 0 ? from : to;
    quad(pixels(r), 12, 12, 36, 36, seen);
    if (list_.vertices.size() == first + 4) {
        auto* v = &list_.vertices[first]; // top left, top right, bottom right, bottom left
        v[0].color = from;
        v[1].color = down ? from : to;
        v[2].color = to;
        v[3].color = down ? to : from;
    }
}

void Kit::frame(const UiRect& r, std::uint32_t c, float thickness) {
    fill({r.x0, r.y0, r.x1, r.y0 + thickness}, c, 0);
    fill({r.x0, r.y1 - thickness, r.x1, r.y1}, c, 0);
    fill({r.x0, r.y0 + thickness, r.x0 + thickness, r.y1 - thickness}, c, 0);
    fill({r.x1 - thickness, r.y0 + thickness, r.x1, r.y1 - thickness}, c, 0);
}

void Kit::icon(const UiRect& r, Icon which, std::uint32_t c) {
    if (which == Icon::None || assets_->icons() == 0) { // no picture beats a white box
        return;
    }
    const float side = std::min(r.width(), r.height()) * scale_;
    const float x = std::round((r.x0 + r.x1) * 0.5f * scale_ - side * 0.5f);
    const float y = std::round((r.y0 + r.y1) * 0.5f * scale_ - side * 0.5f);
    const int i = static_cast<int>(which);
    const auto u = static_cast<float>(i % kIconColumns * kIconCell + kIconMargin);
    const auto v = static_cast<float>(i / kIconColumns * kIconCell + kIconMargin);
    constexpr float size = kIconCell - 2 * kIconMargin;
    quad({x, y, x + side, y + side}, u, v, u + size, v + size, c);
}

void Kit::picture(const UiRect& r, const UiImage& image, bool cover, std::uint32_t tint) {
    if (image.width <= 0 || image.height <= 0 || r.empty()) {
        return;
    }
    const auto w = static_cast<float>(image.width), h = static_cast<float>(image.height);
    const float fit_w = r.width() / w, fit_h = r.height() / h;
    const float k = cover ? std::max(fit_w, fit_h) : std::min(fit_w, fit_h);
    const float cx = (r.x0 + r.x1) * 0.5f, cy = (r.y0 + r.y1) * 0.5f;
    const UiRect at{cx - w * k * 0.5f, cy - h * k * 0.5f, cx + w * k * 0.5f, cy + h * k * 0.5f};
    list_.quad(pixels(at), {0, 0, 1, 1}, image.texture, tint, clips_.back().intersect(pixels(r)));
}

bool Kit::picture(const UiRect& r, const std::string& path, bool cover, std::uint32_t tint) {
    const UiImage* image = path.empty() ? nullptr : assets_->image(path);
    if (!image) {
        return false;
    }
    picture(r, *image, cover, tint);
    return true;
}

void Kit::texture(const UiRect& r, std::uint32_t texture, std::uint32_t tint) {
    list_.quad(pixels(r), {0, 0, 1, 1}, texture, tint, clips_.back());
}

render::UiTextStyle Kit::style_of(const Text& t) {
    render::UiTextStyle s;
    // Big titles are drawn from a smaller atlas: a bigger one would hold the whole alphabet in vain.
    const int wanted = std::max(6, static_cast<int>(std::lround(t.size * scale_)));
    const int baked = std::min(wanted, 120);
    s.font = assets_->font(t.face, baked);
    s.scale = static_cast<float>(wanted) / static_cast<float>(baked);
    s.char_spacing = s.font ? s.font->natural_char_spacing() : 0;
    s.color = t.color;
    s.halign = t.h;
    s.valign = t.v;
    s.single_line = !t.wrap;
    if (t.wrap) {
        s.line_spacing = std::round(t.size * scale_ * 0.12f);
    }
    return s;
}

float Kit::text_width(std::string_view utf8, const Text& style) {
    return render::text_width(utf8, style_of(style)) / scale_;
}

float Kit::text_height(std::string_view utf8, float width, const Text& style) {
    render::UiDrawList none;
    auto s = style_of(style);
    s.valign = VAlign::Top;
    return render::draw_text(none, utf8, {0, 0, width * scale_, 1e6f}, s, {}) / scale_;
}

float Kit::text(const UiRect& r, std::string_view utf8, const Text& style) {
    const auto s = style_of(style);
    const UiRect box{r.x0 * scale_, r.y0 * scale_, r.x1 * scale_, r.y1 * scale_};
    if (!style.wrap && s.font && render::text_width(utf8, s) > box.width() + 1) {
        scratch_ = utf8;
        while (!scratch_.empty()) {
            scratch_.resize(before(scratch_, scratch_.size()));
            const auto size = scratch_.size();
            scratch_ += "…";
            if (render::text_width(scratch_, s) <= box.width()) {
                break;
            }
            scratch_.resize(size);
        }
        utf8 = scratch_;
    }
    // Descenders may leave a tight box: only the clip cuts them.
    const float room = style.wrap ? 0 : style.size * scale_;
    UiRect drawn = box;
    if (style.v == VAlign::Center) {
        drawn.y0 -= room, drawn.y1 += room;
    }
    return render::draw_text(list_, utf8, drawn, s, clips_.back()) / scale_;
}

void Kit::push_clip(const UiRect& r) {
    clips_.push_back(clips_.back().intersect(pixels(r)));
}
void Kit::pop_clip() {
    if (clips_.size() > 1) {
        clips_.pop_back();
    }
}

std::uint32_t Kit::name(std::string_view id) const {
    std::uint32_t h = ids_.back();
    for (const char c : id) {
        h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
    }
    return h ? h : 1;
}
void Kit::push_id(std::string_view id) {
    ids_.push_back(name(id));
}
void Kit::push_id(std::size_t index) {
    push_id("#" + std::to_string(index));
}
void Kit::pop_id() {
    if (ids_.size() > 1) {
        ids_.pop_back();
    }
}
void Kit::block(bool on) {
    blocked_ = std::max(0, blocked_ + (on ? 1 : -1));
}

Kit::Hit Kit::hit(std::string_view id_name, const UiRect& r, bool enabled, bool focusable) {
    Hit out;
    const std::uint32_t id = name(id_name);
    if (!enabled || blocked_ > 0) {
        return out;
    }
    const UiRect p = pixels(r);
    if (focusable) {
        order_.push_back({.id = id,
                          .scroll = open_scrolls_.empty() ? 0 : open_scrolls_.back(),
                          .at = p,
                          .seen = clips_.back().contains((p.x0 + p.x1) * 0.5f, (p.y0 + p.y1) * 0.5f)});
        out.focused = focus_shown_ && focus_ == id;
        if (out.focused && focus_moved_ && !open_scrolls_.empty()) {
            // Walked to with the keyboard: bring it into its list's view.
            Scroll& s = scrolls_[open_scrolls_.back()];
            s.at += std::max(0.0f, r.y1 + 4 - s.view.y1);
            s.at -= std::max(0.0f, s.view.y0 - (r.y0 - 4));
        }
    }
    const float mx = input_->mouse_x, my = input_->mouse_y;
    const bool over = p.contains(mx, my) && clips_.back().contains(mx, my);
    if (over && input_->left_pressed) {
        active_ = id;
        focus_ = id;
    }
    if (over && input_->right_pressed) {
        right_active_ = id;
    }
    active_seen_ |= active_ == id;
    right_seen_ |= right_active_ == id;
    out.over = over && (active_ == 0 || active_ == id);
    out.held = active_ == id && (input_->left_down || input_->left_released);
    out.clicked = (over && active_ == id && input_->left_released) ||
                  (out.focused && (key(Input::Enter) || (key(Input::Space) && !typing_)));
    out.right_clicked = over && right_active_ == id && input_->right_released;
    return out;
}

void Kit::focus_ring(const UiRect& r, const Hit& h) {
    if (h.focused) {
        frame({r.x0 - 3, r.y0 - 3, r.x1 + 3, r.y1 + 3}, color::kInk, 2);
    }
}

std::uint32_t Kit::shade(const Hit& h, std::uint32_t rest) const {
    return h.held && h.over ? color::kWell : h.over ? color::kRaise2 : rest;
}

bool Kit::button(std::string_view label, const UiRect& r, Look look, bool enabled) {
    const Hit h = hit(label, r, enabled);
    const bool main = look == Look::Main && enabled;
    if (main) {
        fill(r, h.held && h.over ? rgb(0xdcb000) : h.over ? color::kSignalOver : color::kSignal);
    } else if (look != Look::Quiet || h.over) {
        fill(r, enabled ? shade(h) : color::kEmpty);
    }
    const float size = std::clamp(r.height() * 0.44f, 16.0f, 22.0f);
    text({r.x0 + 10, r.y0, r.x1 - 10, r.y1}, label,
         {.size = size,
          .color = main      ? color::kDark
                   : enabled ? color::kInk
                             : color::kDim,
          .face = Face::Strong,
          .h = HAlign::Center});
    focus_ring(r, h);
    return h.clicked;
}

bool Kit::icon_button(std::string_view label, const UiRect& r, Icon which, bool enabled, bool on) {
    const Hit h = hit(label, r, enabled);
    fill(r, on ? color::kSignal : enabled ? shade(h) : color::kEmpty);
    const float pad = std::min(r.width(), r.height()) * 0.24f;
    icon({r.x0 + pad, r.y0 + pad, r.x1 - pad, r.y1 - pad}, which,
         on        ? color::kDark
         : enabled ? color::kInk
                   : color::kDim);
    if (h.over) {
        tip(r, label);
    }
    focus_ring(r, h);
    return h.clicked;
}

bool Kit::segmented(std::string_view id, const UiRect& r, std::span<const char* const> names, int& picked,
                    bool enabled) {
    push_id(id);
    fill(r, color::kWell);
    const float w = (r.width() - 8) / static_cast<float>(std::max<std::size_t>(1, names.size()));
    bool changed = false;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const float x = r.x0 + 4 + w * static_cast<float>(i);
        const UiRect cell{x, r.y0 + 4, x + w, r.y1 - 4};
        const bool on = picked == static_cast<int>(i);
        const Hit h = hit(names[i], cell, enabled);
        if (on) {
            fill(cell, enabled ? color::kInk : color::kDim, 2);
        } else if (h.over) {
            fill(cell, color::kRaise, 2);
        }
        text({cell.x0 + 6, cell.y0, cell.x1 - 6, cell.y1}, names[i],
             {.size = 18,
              .color = on        ? color::kDark
                       : enabled ? color::kInk2
                                 : color::kDim,
              .face = Face::Strong,
              .h = HAlign::Center});
        focus_ring(cell, h);
        if (h.clicked && !on) {
            picked = static_cast<int>(i);
            changed = true;
        }
    }
    pop_id();
    return changed;
}

bool Kit::toggle(std::string_view id, const UiRect& r, bool& on, bool enabled) {
    const Hit h = hit(id, r, enabled);
    if (h.clicked) {
        on = !on;
    }
    const float half = r.height() * 0.5f;
    fill(r, !enabled ? color::kEmpty : on ? color::kSignal : h.over ? color::kLine : color::kRaise2, half);
    const float x = on ? r.x1 - r.height() + 4 : r.x0 + 4;
    fill({x, r.y0 + 4, x + r.height() - 8, r.y1 - 4},
         on        ? color::kDark
         : enabled ? color::kInk2
                   : color::kDim,
         half - 4);
    focus_ring(r, h);
    return h.clicked;
}

bool Kit::slider(std::string_view id, const UiRect& r, float& value, float lo, float hi, float step,
                 bool enabled) {
    const Hit h = hit(id, r, enabled);
    if (enabled && blocked_ == 0) {
        order_.back().sideways = true;
    }
    const float was = value, knob = 18;
    if (h.held && hi > lo) {
        const float t =
            std::clamp((mouse_x() - r.x0 - knob / 2) / std::max(1.0f, r.width() - knob), 0.0f, 1.0f);
        value = lo + t * (hi - lo);
    }
    if (h.focused && (key(Input::Left) || key(Input::Right))) {
        const float by = step > 0 ? step : (hi - lo) / 20;
        value += key(Input::Right) ? by : -by;
    }
    if (value != was) {
        if (step > 0) {
            value = lo + std::round((value - lo) / step) * step;
        }
        value = std::clamp(value, lo, hi);
    }
    const float t = hi > lo ? std::clamp((value - lo) / (hi - lo), 0.0f, 1.0f) : 0;
    const float x = r.x0 + t * (r.width() - knob), y = (r.y0 + r.y1) * 0.5f;
    fill({r.x0, y - 3, r.x1, y + 3}, color::kWell, 3);
    fill({r.x0, y - 3, x + knob / 2, y + 3}, enabled ? color::kSignal : color::kLine, 3);
    fill({x, y - knob / 2, x + knob, y + knob / 2},
         !enabled           ? color::kDim
         : h.held || h.over ? color::kInk
                            : color::kSignal,
         knob / 2);
    focus_ring(r, h);
    return value != was;
}

int Kit::stepper(std::string_view id, const UiRect& r, std::string_view value, bool enabled) {
    push_id(id);
    fill(r, color::kWell);
    const float side = r.height();
    int out = 0;
    for (const int d : {-1, 1}) {
        const UiRect cell =
            d < 0 ? UiRect{r.x0, r.y0, r.x0 + side, r.y1} : UiRect{r.x1 - side, r.y0, r.x1, r.y1};
        const Hit h = hit(d < 0 ? "less" : "more", cell, enabled);
        if (h.over) {
            fill(cell, h.held ? color::kFront : color::kRaise);
        }
        const float pad = side * 0.3f;
        icon({cell.x0 + pad, cell.y0 + pad, cell.x1 - pad, cell.y1 - pad}, d < 0 ? Icon::Left : Icon::Right,
             enabled ? color::kInk : color::kDim);
        focus_ring(cell, h);
        if (h.clicked) {
            out = d;
        }
    }
    text({r.x0 + side + 2, r.y0, r.x1 - side - 2, r.y1}, value,
         {.size = 18,
          .color = enabled ? color::kInk : color::kDim,
          .face = Face::Strong,
          .h = HAlign::Center});
    pop_id();
    return out;
}

void Kit::focus_field(std::string_view id) {
    field_wanted_ = name(id);
}

// What the keyboard does to the text that has it. `lines`: Enter starts a new one, and Home and End are left
// to the caller, who knows where lines end.
Kit::Edit Kit::edit(std::string_view id_name, const UiRect& r, std::string& value, std::size_t max_bytes,
                    bool secret, bool enabled, bool lines) {
    const std::uint32_t id = name(id_name);
    const Hit h = hit(id_name, r, enabled);
    if (enabled && blocked_ == 0 &&
        (field_wanted_ == id || (h.over && input_->left_pressed) || (h.focused && field_ == 0))) {
        if (field_ != id) {
            field_ = id;
            caret_ = value.size();
            selected_ = (h.focused || field_wanted_ == id) && !value.empty() && !lines;
        }
        field_wanted_ = 0;
        focus_ = id;
    }
    Edit out{.mine = field_ == id && enabled && blocked_ == 0, .over = h.over};
    if (!out.mine) {
        return out;
    }
    typing_ = true;
    field_lines_ = lines;
    caret_ = std::min(caret_, value.size());
    const auto put = [&](std::string_view typed) {
        if (typed.empty()) {
            return;
        }
        if (selected_) {
            value.clear();
            caret_ = 0;
            selected_ = false;
        }
        for (std::size_t at = 0; at < typed.size();) {
            const std::size_t next = after(typed, at);
            const auto c = static_cast<unsigned char>(typed[at]);
            if (((c >= 0x20 && c != 0x7f) || (lines && c == '\n')) && value.size() + (next - at) <= max_bytes) {
                value.insert(caret_, typed.substr(at, next - at));
                caret_ += next - at;
            }
            at = next;
        }
    };
    put(input_->text);
    if (key(Input::Paste)) {
        put(input_->clipboard);
    }
    if (lines && key(Input::Enter)) {
        put("\n");
    }
    if ((key(Input::Copy) || key(Input::Cut)) && selected_ && !secret) {
        copied_ = value;
    }
    if (selected_ && (key(Input::Backspace) || key(Input::Delete) || (key(Input::Cut) && !secret))) {
        value.clear();
        caret_ = 0;
        selected_ = false;
    } else if (key(Input::Backspace) && caret_ > 0) {
        const std::size_t from = before(value, caret_);
        value.erase(from, caret_ - from);
        caret_ = from;
    } else if (key(Input::Delete)) {
        value.erase(caret_, after(value, caret_) - caret_);
    }
    if (key(Input::SelectAll)) {
        selected_ = !value.empty();
        caret_ = value.size();
    }
    const bool home = key(Input::Home) && !lines, end = key(Input::End) && !lines;
    if (key(Input::Left) || key(Input::Right) || home || end) {
        caret_ = home || (selected_ && key(Input::Left)) ? 0
                 : end || selected_                      ? value.size()
                 : key(Input::Left)                      ? before(value, caret_)
                                                         : after(value, caret_);
        selected_ = false;
    }
    out.entered = key(Input::Enter);
    if (escape_) {
        escape_ = false;
        field_ = 0;
        focus_shown_ = false; // else it would take the keyboard again
    }
    return out;
}

void Kit::text_area(std::string_view id_name, const UiRect& r, std::string& value, std::string_view hint,
                    std::size_t max_bytes) {
    const Edit e = edit(id_name, r, value, max_bytes, false, true, true);
    fill(r, color::kWell);
    if (e.mine || e.over) {
        frame(r, e.mine ? color::kInk : color::kLine, 2);
    }
    const Text style{.size = 18, .v = VAlign::Top};
    const UiRect inner{r.x0 + 14, r.y0 + 12, r.x1 - 14, r.y1 - 12};
    if (value.empty() && !e.mine) {
        text(inner, hint, {.size = 18, .color = color::kDim, .v = VAlign::Top, .wrap = true});
        return;
    }
    // Lines break after the last space that fits.
    struct Line {
        std::size_t from, to;
    };
    std::vector<Line> lines;
    std::size_t from = 0, space = 0;
    for (std::size_t at = 0; at < value.size();) {
        const std::size_t next = after(value, at);
        if (value[at] == '\n') {
            lines.push_back({from, at});
            from = space = next;
        } else {
            if (value[at] == ' ') {
                space = next;
            } else if (at > from &&
                       text_width(std::string_view(value).substr(from, next - from), style) > inner.width() - 2) {
                const std::size_t cut = space > from ? space : at;
                lines.push_back({from, cut});
                from = space = cut;
            }
        }
        at = next;
    }
    lines.push_back({from, value.size()});
    const auto line_of = [&](std::size_t byte) {
        std::size_t i = lines.size() - 1;
        while (i > 0 && lines[i].from > byte) {
            --i;
        }
        return i;
    };
    const auto x_of = [&](const Line& line, std::size_t byte) {
        return text_width(std::string_view(value).substr(line.from, byte - line.from), style);
    };
    // The place in a line nearest to x. The end of a wrapped line is the next one's start.
    const auto nearest = [&](std::size_t i, float x) {
        std::size_t at = lines[i].from;
        const std::size_t last = i + 1 < lines.size() && lines[i + 1].from == lines[i].to && lines[i].to > at
                                     ? before(value, lines[i].to)
                                     : lines[i].to;
        while (at < last && (x_of(lines[i], at) + x_of(lines[i], after(value, at))) * 0.5f < x) {
            at = after(value, at);
        }
        return at;
    };
    constexpr float kLine = 24;
    const auto shift_of = [&](std::size_t i) {
        return e.mine ? std::max(0.0f, static_cast<float>(i + 1) * kLine - inner.height()) : 0.0f;
    };
    std::size_t at = line_of(std::min(caret_, value.size()));
    if (e.mine) {
        const std::size_t was = caret_;
        if (key(Input::Up) && at > 0) {
            caret_ = nearest(at - 1, x_of(lines[at], caret_));
        } else if (key(Input::Down) && at + 1 < lines.size()) {
            caret_ = nearest(at + 1, x_of(lines[at], caret_));
        } else if (key(Input::Home)) {
            caret_ = lines[at].from;
        } else if (key(Input::End)) {
            caret_ = nearest(at, 1e9f);
        } else if (e.over && input_->left_pressed) {
            const float y = mouse_y() - inner.y0 + shift_of(at);
            const auto row = static_cast<std::size_t>(std::max(0.0f, y / kLine));
            caret_ = nearest(std::min(row, lines.size() - 1), mouse_x() - inner.x0);
            selected_ = false;
        }
        selected_ = selected_ && caret_ == was;
        at = line_of(caret_);
    }
    const float shift = shift_of(at);
    push_clip(inner);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const float y = inner.y0 + static_cast<float>(i) * kLine - shift;
        if (y + kLine < inner.y0 || y > inner.y1) {
            continue;
        }
        const auto words = std::string_view(value).substr(lines[i].from, lines[i].to - lines[i].from);
        const float width = text_width(words, style);
        if (e.mine && selected_) {
            fill({inner.x0, y, inner.x0 + width, y + kLine}, color::kRaise2, 0);
        }
        text({inner.x0, y, inner.x0 + width + 40, y + kLine}, words, style);
        if (e.mine && !selected_ && i == at && std::fmod(time_, 1.0) < 0.6) {
            const float x = inner.x0 + x_of(lines[i], caret_);
            fill({x, y, x + 2, y + kLine - 2}, color::kInk, 0);
        }
    }
    pop_clip();
}

bool Kit::field(std::string_view id_name, const UiRect& r, std::string& value, std::string_view hint,
                std::size_t max_bytes, bool secret, bool enabled) {
    const auto [mine, over, entered] = edit(id_name, r, value, max_bytes, secret, enabled, false);
    fill(r, enabled ? color::kWell : color::kEmpty);
    if (mine) {
        frame(r, color::kInk, 2);
    } else if (over) {
        frame(r, color::kLine, 2);
    }
    const Text style{.size = 18, .color = enabled ? color::kInk : color::kDim};
    std::string shown = value;
    std::size_t caret = std::min(caret_, value.size());
    if (secret) {
        std::size_t letters = 0, left = 0;
        for (std::size_t at = 0; at < value.size(); at = after(value, at)) {
            left += at < caret;
            ++letters;
        }
        shown.assign(letters, '*');
        caret = left;
    }
    const UiRect inner{r.x0 + 12, r.y0, r.x1 - 12, r.y1};
    if (shown.empty() && !mine) {
        text(inner, hint, {.size = 18, .color = color::kDim});
        return entered;
    }
    push_clip(inner);
    const float caret_x = text_width(std::string_view(shown).substr(0, caret), style);
    const float shift = mine ? std::max(0.0f, caret_x + 4 - inner.width()) : 0;
    const float whole = text_width(shown, style);
    const float middle = (r.y0 + r.y1) * 0.5f;
    if (mine && selected_) {
        fill({inner.x0 - shift, middle - 12, inner.x0 - shift + whole, middle + 12}, color::kRaise2, 0);
    }
    text({inner.x0 - shift, r.y0, inner.x0 - shift + whole + 40, r.y1}, shown, style);
    if (mine && !selected_ && std::fmod(time_, 1.0) < 0.6) {
        fill({inner.x0 - shift + caret_x, middle - 12, inner.x0 - shift + caret_x + 2, middle + 12},
             color::kInk, 0);
    }
    pop_clip();
    return entered;
}

float Kit::begin_scroll(std::string_view id_name, const UiRect& r) {
    const std::uint32_t id = name(id_name);
    Scroll& s = scrolls_[id];
    s.view = r;
    const float most = std::max(0.0f, s.content - r.height());
    if (s.to_end) {
        s.at = most;
        s.to_end = false;
    }
    const bool over = blocked_ == 0 && r.contains(mouse_x(), mouse_y()) &&
                      clips_.back().contains(input_->mouse_x, input_->mouse_y);
    if (over) {
        s.at -= input_->wheel * 60;
    }
    if (most > 0) {
        const float length = std::max(28.0f, r.height() * r.height() / s.content);
        const UiRect lane{r.x1 - kBar - 6, r.y0, r.x1, r.y1};
        const Hit h = hit(id_name, lane, true, false);
        if (h.held) {
            s.at = (mouse_y() - r.y0 - length / 2) / std::max(1.0f, r.height() - length) * most;
        }
        s.at = std::clamp(s.at, 0.0f, most);
        const float y = r.y0 + s.at / most * (r.height() - length);
        fill({r.x1 - kBar, y, r.x1, y + length}, h.held || h.over ? color::kInk2 : color::kLine, 3);
    }
    s.at = std::clamp(s.at, 0.0f, most);
    open_scrolls_.push_back(id);
    push_clip(most > 0 ? UiRect{r.x0, r.y0, r.x1 - kBar - 6, r.y1} : r);
    return -std::round(s.at * scale_) / scale_;
}

void Kit::end_scroll(float content_bottom) {
    if (open_scrolls_.empty()) {
        return;
    }
    Scroll& s = scrolls_[open_scrolls_.back()];
    s.content = content_bottom - s.view.y0;
    open_scrolls_.pop_back();
    pop_clip();
}

void Kit::scroll_to_end(std::string_view id) {
    scrolls_[name(id)].to_end = true;
}

void Kit::scroll_into_view(std::string_view id, float top, float bottom) {
    Scroll& s = scrolls_[name(id)];
    s.at = std::min(std::max(s.at, bottom - s.view.y1), top - s.view.y0);
}

void Kit::tip(const UiRect& at, std::string_view text) {
    tip_ = text;
    tip_at_ = at;
}

bool Kit::escape() {
    const bool was = escape_ && blocked_ == 0;
    if (was) {
        escape_ = false;
    }
    return was;
}

} // namespace oe::ui::modern
