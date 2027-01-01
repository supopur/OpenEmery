#include "studio_curves.hpp"

#include "studio_keys.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>

namespace oe::viewer {
namespace {

namespace km = ui::modern;
using km::UiRect;
using studio::Ease;
using studio::Handle;
using studio::Key;
using studio::ValueKind;

constexpr float kGrab = 10, kSlop = 4;
constexpr double kDoubleClick = 0.35;

// A track as a line: each key has a height. One number: the value (its logarithm where it blends so).
// Several (places, directions, colours): how many keys are behind, so the line shows the pace.
struct Line {
    studio::Track track;
    studio::ValueInfo info;
    bool single = true, logs = false, speed = false;
    std::vector<double> at;

    Line(const studio::Track& from, studio::ValueInfo what) : track(from), info(what) {
        const std::vector<Key>& keys = track.keys;
        single = info.components == 1;
        speed = track.id == "speed";
        logs = single && info.kind == ValueKind::Log;
        for (const Key& k : keys) logs = logs && k.value[0] > 0;
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const double v = static_cast<double>(keys[i].value[0]);
            if (!single) {
                at.push_back(static_cast<double>(i));
            } else if (logs) {
                at.push_back(std::log(v));
            } else if (info.kind == ValueKind::Azimuth && i > 0) {
                at.push_back(at.back() + std::remainder(v - static_cast<double>(keys[i - 1].value[0]), 360.0));
            } else {
                at.push_back(v);
            }
        }
    }

    double length_of(std::size_t i) const { return track.keys[i + 1].time - track.keys[i].time; }

    // The height `u` (0..1) of the way from key i to the next.
    double height(std::size_t i, double u) const {
        const Key &a = track.keys[i], &b = track.keys[i + 1];
        if (info.kind == ValueKind::Step || a.ease == Ease::Hold) return u < 1 ? at[i] : at[i + 1];
        if (a.ease == Ease::Smooth && single && !speed) {
            const auto v = studio::sample(track, info.kind, a.time + u * length_of(i));
            const double x = v ? static_cast<double>((*v)[0]) : 0.0;
            if (logs) return std::log(std::max(x, 1e-9));
            if (info.kind == ValueKind::Azimuth) {
                return at[i] + std::remainder(x - static_cast<double>(a.value[0]), 360.0);
            }
            return x;
        }
        Key from = a, to = b;
        if (speed) { // as studio::speed_at
            from.out.y = std::clamp(from.out.y, 0.0f, 1.0f);
            to.in.y = std::clamp(to.in.y, 0.0f, 1.0f);
        }
        return at[i] + (at[i + 1] - at[i]) * static_cast<double>(studio::eased(from, to, static_cast<float>(u)));
    }

    float value_at(double h) const {
        if (logs) return static_cast<float>(std::exp(h));
        if (info.kind == ValueKind::Azimuth) return static_cast<float>(h - std::floor(h / 360.0) * 360.0);
        return static_cast<float>(h);
    }

    bool bends(std::size_t i) const { // the way from key i has handles
        return i + 1 < track.keys.size() && info.kind != ValueKind::Step && track.keys[i].ease != Ease::Hold &&
               length_of(i) > 0;
    }

    // The handles of that way, also of one that is no Bezier curve: then those that draw it the same.
    std::pair<Handle, Handle> handles(std::size_t i) const {
        const Key &a = track.keys[i], &b = track.keys[i + 1];
        if (a.ease == Ease::Bezier) return {a.out, b.in};
        std::pair<Handle, Handle> out{{1.0f / 3, 0}, {2.0f / 3, 1}};
        const double rise = at[i + 1] - at[i];
        if (std::abs(rise) < 1e-9) return out;
        constexpr double kStep = 1e-3;
        out.first.y = static_cast<float>((height(i, kStep) - at[i]) / kStep / 3 / rise);
        out.second.y = static_cast<float>(1 - (at[i + 1] - height(i, 1 - kStep)) / kStep / 3 / rise);
        return out;
    }
};

void bend(std::vector<Key>& keys, const Line& line, std::size_t i) { // makes the way from key i a Bezier curve
    if (keys[i].ease == Ease::Bezier) return;
    const auto [out, in] = line.handles(i);
    keys[i].out = out;
    keys[i + 1].in = in;
    keys[i].ease = Ease::Bezier;
}

} // namespace

void StudioCurves::draw(km::Kit& kit, StudioState& state, const studio::TrackRef& ref, const View& view,
                        bool locked) {
    const auto info = studio::value_info(ref.id);
    const studio::Track* track = studio_track(state.project, ref);
    if (!info || !track || track->keys.empty()) {
        held_ = Held::None;
        return;
    }
    const UiRect& area = view.area;
    const auto x_of = [&](double t) {
        return view.left + static_cast<float>((view.start + t - view.scroll) * view.per_second);
    };
    const auto t_of = [&](float x) {
        return view.scroll + static_cast<double>(x - view.left) / view.per_second - view.start;
    };
    const float top = area.y0 + 16, bottom = area.y1 - 16;
    const auto y_of = [&](double h) {
        return bottom - static_cast<float>((h - low_) / (high_ - low_)) * (bottom - top);
    };
    const auto h_of = [&](float y) {
        return low_ + static_cast<double>((bottom - y) / (bottom - top)) * (high_ - low_);
    };
    if (bottom - top < 20) return;

    const km::Input& in = kit.input();
    const km::Kit::Hit hit = kit.hit("curves", area, !locked, false);
    const float mx = kit.mouse_x(), my = kit.mouse_y();
    const auto same = [](const studio::TrackRef& a, const studio::TrackRef& b) {
        return a.clip == b.clip && a.camera == b.camera && a.sound == b.sound && a.id == b.id;
    };
    if (held_ != Held::None && (!in.left_down || !hit.held || locked || !same(ref, ref_) || key_ >= before_.size())) {
        held_ = Held::None;
        state.history.seal();
    }

    const Line now(*track, *info);
    if (held_ == Held::None) {
        low_ = high_ = now.at.front();
        for (std::size_t i = 0; i < now.at.size(); ++i) {
            for (int n = 0; n <= 12; ++n) {
                const double h = i + 1 < now.at.size() ? now.height(i, n / 12.0) : now.at[i];
                low_ = std::min(low_, h);
                high_ = std::max(high_, h);
            }
        }
        const double largest = std::max(std::abs(low_), std::abs(high_));
        const double span = std::max(high_ - low_, now.logs ? 0.2 : largest > 0 ? largest * 0.1 : 1.0);
        const double middle = (low_ + high_) / 2;
        low_ = middle - span * 0.6;
        high_ = middle + span * 0.6;
    }

    const auto picked_key = [&](const std::vector<Key>& keys) {
        std::size_t i = 0;
        const bool mine = state.pick.kind == StudioPick::Kind::Key && state.pick.clip == ref.clip &&
                          state.pick.camera == ref.camera && state.pick.item == ref.sound && state.pick.track == ref.id;
        while (i < keys.size() && !(mine && std::abs(keys[i].time - state.pick.time) <= studio::kSameTime)) ++i;
        return i;
    };
    const auto pick = [&](double time) {
        state.pick = {StudioPick::Kind::Key, ref.clip, ref.camera, ref.sound, ref.id, time};
    };
    const auto put = [&](const char* label, const char* merge, const std::vector<Key>& keys) {
        state.edit(label, merge, [&](studio::Project& p) {
            if (studio::Track* to = studio::ensure_track(p, ref)) to->keys = keys;
        });
    };
    // Where a handle is: first the one that leaves key i, second the one that arrives at the next.
    struct Point {
        float x = 0, y = 0;
    };
    const auto handle_points = [&](const Line& line, std::size_t i) {
        const auto [out, arriving] = line.handles(i);
        const auto place = [&](Handle h) {
            return Point{x_of(line.track.keys[i].time + static_cast<double>(h.x) * line.length_of(i)),
                         y_of(line.at[i] + static_cast<double>(h.y) * (line.at[i + 1] - line.at[i]))};
        };
        return std::pair<Point, Point>{place(out), place(arriving)};
    };
    const auto near = [&](Point p) { return std::hypot(p.x - mx, p.y - my) <= kGrab; };
    const double frame = 1.0 / static_cast<double>(std::max(state.project.fps, 1u));
    const auto on_frame = [&](double t) { // whole frames of the film
        return state.snap ? std::round((view.start + t) / frame) * frame - view.start : t;
    };

    if (hit.held && in.left_pressed && held_ == Held::None) {
        const std::vector<Key>& keys = now.track.keys;
        const std::size_t picked = picked_key(keys);
        if (picked < keys.size() && now.bends(picked) && near(handle_points(now, picked).first)) {
            held_ = Held::Out;
            key_ = picked;
        } else if (picked < keys.size() && picked > 0 && now.bends(picked - 1) &&
                   near(handle_points(now, picked - 1).second)) {
            held_ = Held::In;
            key_ = picked;
        } else {
            for (std::size_t i = 0; i < keys.size(); ++i) {
                if (near({x_of(keys[i].time), y_of(now.at[i])})) {
                    held_ = Held::Key;
                    key_ = i;
                    pick(keys[i].time);
                }
            }
        }
        if (held_ != Held::None) {
            ref_ = ref;
            before_ = keys;
            press_x_ = mx;
            press_y_ = my;
            moved_x_ = moved_y_ = false;
            clicked_at_ = -1;
        } else if (clicked_at_ >= 0 && kit.time() - clicked_at_ < kDoubleClick &&
                   std::hypot(mx - clicked_x_, my - clicked_y_) < kGrab) {
            // A double click: a key there that leaves the values as they are, or nearly.
            clicked_at_ = -1;
            Key fresh;
            fresh.time = std::max(on_frame(t_of(mx)), 0.0);
            const auto value = studio::sample(now.track, info->kind, fresh.time);
            if (value) fresh.value = *value;
            if (now.speed) fresh.value = {static_cast<float>(studio::speed_at(now.track, fresh.time)), 0, 0, 0};
            put("Add key", "", [&] {
                studio::Track changed = now.track;
                studio::insert_key(changed, fresh);
                return changed.keys;
            }());
            pick(fresh.time);
        } else {
            clicked_at_ = kit.time();
            clicked_x_ = mx;
            clicked_y_ = my;
        }
    }

    if (held_ != Held::None) {
        moved_x_ = moved_x_ || std::abs(mx - press_x_) > kSlop;
        moved_y_ = moved_y_ || std::abs(my - press_y_) > kSlop;
        studio::Track was = now.track;
        was.keys = before_;
        const Line line(was, *info);
        std::vector<Key> keys = before_;
        if (held_ == Held::Key && (moved_x_ || moved_y_)) {
            Key& k = keys[key_];
            if (moved_x_) { // stays between its neighbours
                const double least = key_ > 0 ? keys[key_ - 1].time + frame : 0.0;
                const double most = key_ + 1 < keys.size() ? keys[key_ + 1].time - frame : studio::kMaxClipSeconds;
                const double to = on_frame(k.time + static_cast<double>(mx - press_x_) / view.per_second);
                if (least <= most) k.time = std::clamp(to, least, most);
            }
            if (moved_y_ && line.single) {
                const auto [lo, hi] = value_range(ref.id);
                const float value = line.value_at(line.at[key_] + h_of(my) - h_of(press_y_));
                k.value[0] = info->kind == ValueKind::Azimuth ? value : std::clamp(value, lo, hi);
            }
            const double time = k.time;
            put("Move key", "curve", keys);
            pick(time);
        } else if (held_ != Held::Key && (moved_x_ || moved_y_)) {
            const bool leaves = held_ == Held::Out;
            const std::size_t i = leaves ? key_ : key_ - 1;
            bend(keys, line, i);
            Handle& handle = leaves ? keys[i].out : keys[i + 1].in;
            const double rise = line.at[i + 1] - line.at[i];
            handle.x = static_cast<float>(std::clamp((t_of(mx) - keys[i].time) / line.length_of(i), 0.0, 1.0));
            if (std::abs(rise) > 1e-9) {
                const double y = (h_of(my) - line.at[i]) / rise;
                handle.y = static_cast<float>(line.speed ? std::clamp(y, 0.0, 1.0) : std::clamp(y, -4.0, 5.0));
            }
            // The handle across the key keeps the line straight through it.
            const bool has_other = leaves ? key_ > 0 : key_ + 1 < keys.size();
            const std::size_t j = has_other && leaves ? key_ - 1 : key_; // the way on the other side
            if (!view.apart && has_other && line.bends(j)) {
                bend(keys, line, j);
                const double other = line.at[j + 1] - line.at[j];
                const double run = (leaves ? static_cast<double>(handle.x) : 1 - static_cast<double>(handle.x)) *
                                   line.length_of(i);
                const double up = (leaves ? static_cast<double>(handle.y) : 1 - static_cast<double>(handle.y)) * rise;
                if (std::abs(other) > 1e-9 && run > 1e-6) {
                    Handle& across = leaves ? keys[j + 1].in : keys[j].out;
                    const double far = (leaves ? 1 - static_cast<double>(across.x) : static_cast<double>(across.x)) *
                                       line.length_of(j);
                    const double y = up / run * far / other;
                    across.y = static_cast<float>(std::clamp(leaves ? 1 - y : y, line.speed ? 0.0 : -4.0,
                                                             line.speed ? 1.0 : 5.0));
                }
            }
            put("Curve", "curve", keys);
        }
    }

    // --- Drawing. The film may have changed above.
    track = studio_track(state.project, ref);
    if (!track || track->keys.empty()) return;
    const Line line(*track, *info);
    const std::vector<Key>& keys = line.track.keys;
    kit.push_clip(area);
    kit.fill(area, km::color::kFront, 0);
    const float from = std::max(x_of(0), area.x0), to = std::min(x_of(view.length), area.x1);
    if (to > from) kit.fill({from, area.y0, to, area.y1}, km::color::kPanel, 0);
    const auto text_of = [&](double h) { return value_text(ref.id, line.value_at(h)); };
    for (int n = 0; n <= 4; ++n) {
        const double h = low_ + (high_ - low_) * n / 4;
        const float y = y_of(h);
        kit.fill({area.x0, y, area.x1, y + 1}, km::color::kLine, 0);
        if (line.single) {
            kit.text({area.x0 + 6, y - 16, area.x0 + 96, y}, text_of(h), {.size = 14, .color = km::color::kDim});
        }
    }

    const float s = kit.scale();
    const UiRect cut = kit.pixels(area);
    const auto stroke = [&](Point a, Point b, float width, std::uint32_t color) {
        kit.list().line(a.x * s, a.y * s, b.x * s, b.y * s, width * s, color, cut);
    };
    const auto curve = [&](Point a, Point b) { stroke(a, b, 2, km::color::kInk); };
    Point last{area.x0, y_of(line.at.front())};
    curve(last, {x_of(keys.front().time), last.y});
    for (std::size_t i = 0; i + 1 < keys.size(); ++i) {
        const float x0 = x_of(keys[i].time), x1 = x_of(keys[i + 1].time);
        if (x1 < area.x0 || x0 > area.x1) continue;
        last = {x0, y_of(line.at[i])};
        if (keys[i].ease == Ease::Hold || info->kind == ValueKind::Step) {
            curve(last, {x1, last.y});
            curve({x1, last.y}, {x1, y_of(line.at[i + 1])});
            continue;
        }
        const float begin = std::max(x0, area.x0 - 3), end = std::min(x1, area.x1 + 3);
        for (float x = begin; x1 > x0; x += 3) {
            const float at = std::min(x, end);
            const Point p{at, y_of(line.height(i, static_cast<double>((at - x0) / (x1 - x0))))};
            if (at > begin) curve(last, p);
            last = p;
            if (x >= end) break;
        }
    }
    curve({x_of(keys.back().time), y_of(line.at.back())}, {area.x1, y_of(line.at.back())});

    const std::size_t picked = picked_key(keys);
    if (picked < keys.size()) {
        const Point centre{x_of(keys[picked].time), y_of(line.at[picked])};
        const auto handle = [&](Point p) {
            stroke(centre, p, 1.5f, km::color::kSignal);
            kit.fill({p.x - 5, p.y - 5, p.x + 5, p.y + 5}, km::color::kSignal, 5);
        };
        if (line.bends(picked)) handle(handle_points(line, picked).first);
        if (picked > 0 && line.bends(picked - 1)) handle(handle_points(line, picked - 1).second);
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const float x = x_of(keys[i].time), y = y_of(line.at[i]);
        if (x < area.x0 - 8 || x > area.x1 + 8) continue;
        kit.fill({x - 5, y - 5, x + 5, y + 5}, i == picked ? km::color::kSignal : km::color::kInk, 1);
        if (i == picked && line.single) {
            kit.text({x + 10, y - 24, x + 120, y - 4}, text_of(line.at[i]),
                     {.size = 15, .color = km::color::kSignal, .face = km::Face::Strong});
        }
    }
    kit.pop_clip();
}

} // namespace oe::viewer
