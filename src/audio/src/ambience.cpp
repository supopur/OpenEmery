#include "oe/audio/ambience.hpp"

#include <algorithm>
#include <cmath>

namespace oe::audio {

AmbientField::AmbientField(Engine& engine, AmbienceSettings settings) : engine_(engine), settings_(settings) {}

AmbientField::~AmbientField() {
    clear();
}

void AmbientField::start(Item& item) {
    // A cheap deterministic sequence spreads the start points over the loop.
    seed_ = seed_ * 1664525u + 1013904223u;
    VoiceParams p;
    p.bus = Bus::Ambience;
    p.volume = item.area.volume;
    p.priority = settings_.priority;
    p.loop = true;
    p.positional = true;
    p.attenuation = settings_.attenuation;
    p.position = item.sent_position;
    p.spread = std::max(item.sent_spread, 0.0f);
    p.start_seconds = static_cast<float>(item.area.clip->seconds() * (seed_ >> 8) / double(1u << 24));
    p.fade_in_seconds = settings_.fade_in_seconds;
    item.voice = engine_.play(item.area.clip, p);
}

void AmbientField::add(AmbientArea area) {
    if (!area.clip || area.polygon.size() < 3) {
        return;
    }
    Item item;
    item.area = std::move(area);
    // Until the first update: the middle of the area.
    Vec2 c{};
    for (const Vec2& q : item.area.polygon) {
        c.x += q.x;
        c.y += q.y;
    }
    const float n = static_cast<float>(item.area.polygon.size());
    item.sent_position = {c.x / n, c.y / n, item.area.height};
    start(item);
    items_.push_back(std::move(item));
}

void AmbientField::clear(float fade_seconds) {
    for (const Item& item : items_) {
        engine_.stop(item.voice, fade_seconds);
    }
    items_.clear();
    inside_ = 0;
}

void AmbientField::update(const Listener& listener) {
    inside_ = 0;
    const Vec2 lp{listener.position.x, listener.position.y};
    for (Item& item : items_) {
        bool in = false;
        const Vec2 q = nearest_point_in_polygon(item.area.polygon, lp, &in);
        Vec3 pos;
        float spread = 1;
        float dist = 0;
        if (in) {
            ++inside_;
            pos = listener.position;
        } else {
            pos = {q.x, q.y, item.area.height};
            dist = std::hypot(q.x - lp.x, q.y - lp.y);
            spread = std::clamp(1 - dist / std::max(settings_.surround_distance, 1.0f), 0.0f, 1.0f);
        }
        item.inside = in;
        item.distance = dist;
        const float moved = std::abs(pos.x - item.sent_position.x) + std::abs(pos.y - item.sent_position.y) +
                            std::abs(pos.z - item.sent_position.z);
        if (!engine_.playing(item.voice)) {
            item.sent_position = pos;
            item.sent_spread = spread;
            start(item); // dropped at the voice limit before, or never started
            continue;
        }
        if (moved > 1.0f) {
            engine_.set_position(item.voice, pos);
            item.sent_position = pos;
        }
        if (std::abs(spread - item.sent_spread) > 0.01f) {
            engine_.set_spread(item.voice, spread);
            item.sent_spread = spread;
        }
    }
}

void AmbientField::areas(std::vector<AreaInfo>& out) const {
    out.clear();
    out.reserve(items_.size());
    for (const Item& item : items_) {
        out.push_back({
            item.area.name,
            item.sent_position,
            std::max(item.sent_spread, 0.0f),
            item.area.volume,
            item.distance,
            item.inside,
            item.voice,
        });
    }
}

} // namespace oe::audio
