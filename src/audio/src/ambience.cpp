#include "oe/audio/ambience.hpp"
#include "oe/audio/library.hpp"

#include <algorithm>
#include <cmath>

namespace oe::audio {

namespace {

// A sound's name as scripts and maps write it: the file without folders, in lower case.
std::string sound_key(std::string_view text, bool file) {
    if (file) {
        if (const auto slash = text.find_last_of("/\\:"); slash != std::string_view::npos) {
            text.remove_prefix(slash + 1);
        }
    }
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

float coverage_gain(double coverage) {
    if (!(coverage > 0)) return 0;
    const double level = std::min(-700.0, std::round(5000 * (std::log1p(std::expm1(1.0) * coverage) - 1)));
    return static_cast<float>(std::pow(10.0, level / 2000));
}

} // namespace

float ambient_gain(std::size_t hits, std::size_t visible, float multiplier) {
    if (hits <= 10 || hits > visible) return 0;
    return coverage_gain(static_cast<double>(hits) * multiplier / (static_cast<double>(visible) + 1));
}

AmbientMap AmbientMap::load(const model::Map& map, SoundLibrary& library) {
    std::vector<AmbientArea> areas;
    for (const auto& e : map.entities) {
        if (e.kind != model::MapEntityKind::Sound) {
            continue;
        }
        if (e.reference.empty() || !e.area) {
            continue;
        }
        AmbientArea a;
        a.name = e.name;
        a.file = e.reference;
        float z = 0;
        for (const Vec3& p : e.area->points) {
            a.polygon.push_back({p.x, p.y});
            z += p.z;
        }
        a.height = e.area->points.empty() ? 0 : z / static_cast<float>(e.area->points.size());
        a.clip = library.clip("mod:Audio/Ambient/" + e.reference); // null if missing: logged once
        if (a.clip) {
            areas.push_back(std::move(a));
        }
    }
    return build(map, std::move(areas));
}

AmbientMap AmbientMap::build(const model::Map& map, std::vector<AmbientArea> areas) {
    AmbientMap out;
    const auto& t = map.terrain;
    auto size = model::cell_grid_size(map);
    if (t.width < 2 || t.height < 2 || t.heights.size() != std::size_t(t.width) * t.height ||
        !(t.spacing > 0) || areas.empty()) return out;
    if (!size.count()) size = {t.width - 1, t.height - 1};
    const float dx = static_cast<float>(t.width - 1) / static_cast<float>(size.x);
    const float dy = static_cast<float>(t.height - 1) / static_cast<float>(size.y);
    out.centres.reserve(size.count());
    for (std::uint32_t y = 0; y < size.y; ++y) {
        const float row = (static_cast<float>(y) + 0.5f) * dy;
        const auto iy = std::min(t.height - 1, static_cast<std::uint32_t>(row));
        for (std::uint32_t x = 0; x < size.x; ++x) {
            const float column = (static_cast<float>(x) + 0.5f) * dx;
            const auto ix = std::min(t.width - 1, static_cast<std::uint32_t>(column));
            out.centres.push_back({t.origin.x + column * t.spacing, t.origin.y + row * t.spacing,
                                   t.heights[std::size_t(iy) * t.width + ix]});
        }
    }
    // Scan the polygon by rows. Shared clips count each visible cell only once.
    std::vector<float> crossings;
    for (auto& a : areas) {
        if (!a.clip || a.polygon.size() < 3) continue;
        auto it = std::find_if(out.slots.begin(), out.slots.end(),
                               [&](const auto& s) { return s.area.clip == a.clip; });
        if (it == out.slots.end()) {
            out.slots.push_back({a, {}, {}, {}});
            it = out.slots.end() - 1;
        }
        // Keep the original cells per polygon for distance mixing only on shared clips.
        if (it->names.size() == 1) it->regions.push_back({it->area.polygon, it->cells});
        const auto start = std::ssize(it->cells);
        it->names.push_back(sound_key(a.name, false));
        for (std::uint32_t y = 0; y < size.y; ++y) {
            const auto first = out.centres.begin() + std::size_t(y) * size.x;
            const float py = first->y;
            crossings.clear();
            Vec2 p = a.polygon.back();
            for (const Vec2 q : a.polygon) {
                if ((p.y > py) != (q.y > py)) {
                    const float x = p.x + (q.x - p.x) * ((py - p.y) / (q.y - p.y));
                    if (std::isfinite(x)) crossings.push_back(x);
                }
                p = q;
            }
            std::sort(crossings.begin(), crossings.end());
            for (std::size_t i = 1; i < crossings.size(); i += 2) {
                const auto begin = std::lower_bound(first, first + size.x, crossings[i - 1],
                                                     [](Vec3 v, float x) { return v.x < x; });
                for (auto cell = begin; cell != first + size.x && cell->x < crossings[i]; ++cell)
                    it->cells.push_back(static_cast<std::uint32_t>(cell - out.centres.begin()));
            }
        }
        if (it->names.size() > 1) {
            it->regions.push_back({std::move(a.polygon), {it->cells.begin() + start, it->cells.end()}});
        }
    }
    for (auto& s : out.slots) {
        std::sort(s.cells.begin(), s.cells.end());
        s.cells.erase(std::unique(s.cells.begin(), s.cells.end()), s.cells.end());
    }
    return out;
}

AmbientField::AmbientField(Engine& engine, AmbienceSettings settings) : engine_(engine), settings_(settings) {}

AmbientField::~AmbientField() {
    clear();
}

void AmbientField::start(Item& item) {
    // A cheap deterministic sequence spreads the start points over the loop.
    seed_ = seed_ * 1664525u + 1013904223u;
    VoiceParams p;
    p.bus = Bus::Ambience;
    p.volume = item.gain;
    p.priority = settings_.priority;
    p.loop = true;
    p.positional = !item.mapped;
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
    add_item(std::move(item));
}

void AmbientField::add_map(AmbientMap map) {
    std::erase_if(items_, [&](const Item& item) {
        if (item.mapped) engine_.stop(item.voice, 0);
        return item.mapped;
    });
    centres_ = std::move(map.centres);
    counted_.clear();
    for (auto& slot : map.slots) {
        Item item;
        item.area = std::move(slot.area);
        item.names = std::move(slot.names);
        item.cells = std::move(slot.cells);
        item.regions = std::move(slot.regions);
        if (!item.regions.empty()) counted_.resize(centres_.size());
        item.mapped = true;
        add_item(std::move(item));
    }
}

bool AmbientField::matches(const Item& item, bool by_file, std::string_view key) {
    if (by_file) return sound_key(item.area.file, true) == key;
    if (!item.mapped) return sound_key(item.area.name, false) == key;
    return std::find(item.names.begin(), item.names.end(), key) != item.names.end();
}

void AmbientField::add_item(Item item) {
    // Until the first update: the middle of the area.
    Vec2 c{};
    for (const Vec2& q : item.area.polygon) {
        c.x += q.x;
        c.y += q.y;
    }
    const float n = static_cast<float>(item.area.polygon.size());
    item.sent_position = {c.x / n, c.y / n, item.area.height};
    for (const Volume& v : volumes_) {
        if (matches(item, v.by_file, v.name)) {
            item.area.volume = v.volume;
        }
    }
    if (!item.mapped) {
        item.gain = item.area.volume;
        start(item);
    }
    items_.push_back(std::move(item));
}

void AmbientField::set_volume(std::string_view name, bool by_file, float volume) {
    const std::string key = sound_key(name, by_file);
    auto it = std::find_if(volumes_.begin(), volumes_.end(),
                           [&](const Volume& v) { return v.by_file == by_file && v.name == key; });
    if (it == volumes_.end()) {
        volumes_.push_back({key, by_file, volume});
    } else if (it->volume == volume) {
        return; // asked for every frame
    } else {
        it->volume = volume;
    }
    for (Item& item : items_) {
        if (matches(item, by_file, key)) {
            item.area.volume = volume;
            if (!item.mapped) {
                item.gain = volume;
                engine_.set_volume(item.voice, volume);
            }
        }
    }
}

void AmbientField::clear(float fade_seconds) {
    for (const Item& item : items_) {
        engine_.stop(item.voice, fade_seconds);
    }
    items_.clear();
    centres_.clear();
    counted_.clear();
    inside_ = 0;
}

float AmbientField::map_gain(Item& item, std::span<const std::uint8_t> visible, std::size_t total, Vec2 focus) {
    const auto distance = [&](const auto& polygon) {
        const Vec2 p = nearest_point_in_polygon(polygon, focus);
        return std::hypot(p.x - focus.x, p.y - focus.y);
    };
    const auto fade = [&](float d) {
        const auto& a = settings_.attenuation;
        if (d <= a.min_distance) return 1.f;
        if (d >= a.max_distance) return 0.f;
        const float t = (d - a.min_distance) / (a.max_distance - a.min_distance);
        return 1 - t * t * (3 - 2 * t);
    };
    // Inside the footprint the listener hears the full area, even if the camera
    // faces away. Blend back to the visibility mix just outside the nearest edge.
    const auto local_mix = [&](float exterior) {
        const float width = std::min(settings_.surround_distance, settings_.attenuation.max_distance);
        if (item.distance >= width) return exterior;
        const float t = item.distance / width;
        return std::lerp(coverage_gain(item.area.volume) * fade(item.distance), exterior, t * t * (3 - 2 * t));
    };
    if (item.regions.empty()) {
        item.distance = distance(item.area.polygon);
        if (item.distance == 0) return coverage_gain(item.area.volume);
        const float weight = fade(item.distance);
        if (weight == 0) return 0;
        std::size_t hits = 0;
        for (auto i : item.cells) hits += i < visible.size() && visible[i] != 0;
        return local_mix(weight * ambient_gain(hits, total, item.area.volume));
    }

    // Nearest first: a shared cell belongs to the loudest region. Fade only the
    // increase in coverage gain each region adds, preserving the cap and hit threshold.
    for (auto& r : item.regions) r.distance = distance(r.polygon);
    std::sort(item.regions.begin(), item.regions.end(),
              [](const auto& a, const auto& b) { return a.distance < b.distance; });
    item.distance = item.regions.front().distance;
    if (item.distance == 0) return coverage_gain(item.area.volume);
    std::size_t hits = 0;
    float previous = 0, gain = 0;
    for (const auto& r : item.regions) {
        const float weight = fade(r.distance);
        if (weight == 0) break;
        for (auto i : r.cells) {
            if (i < visible.size() && visible[i] && !counted_[i]) {
                counted_[i] = 1;
                ++hits;
            }
        }
        const float level = ambient_gain(hits, total, item.area.volume);
        gain += weight * (level - previous);
        previous = level;
    }
    for (auto i : item.cells) {
        if (i < counted_.size()) counted_[i] = 0;
    }
    return local_mix(gain);
}

void AmbientField::update_map(std::span<const std::uint8_t> visible, std::optional<Vec2> focus) {
    if (visible.size() != centres_.size()) return;
    const auto total = static_cast<std::size_t>(std::count_if(visible.begin(), visible.end(),
                                                              [](auto v) { return v != 0; }));
    for (Item& item : items_) {
        if (!item.mapped) continue;
        float gain;
        if (focus) {
            gain = map_gain(item, visible, total, *focus);
            item.inside = item.distance == 0;
        } else {
            std::size_t hits = 0;
            for (auto i : item.cells) hits += i < visible.size() && visible[i] != 0;
            gain = ambient_gain(hits, total, item.area.volume);
            item.distance = 0;
            item.inside = hits > 0;
        }
        if (gain == 0) {
            if (item.gain > 0) engine_.stop(item.voice, settings_.fade_in_seconds);
            item.voice = {};
        } else if (!engine_.playing(item.voice)) {
            item.gain = gain;
            start(item);
        } else if (item.gain != gain) {
            engine_.set_volume(item.voice, gain);
        }
        item.gain = gain;
    }
}

void AmbientField::update(const Listener& listener) {
    inside_ = 0;
    const Vec2 lp{listener.position.x, listener.position.y};
    for (Item& item : items_) {
        if (item.mapped) {
            inside_ += item.inside;
            // A higher-priority voice may have evicted a loop while the view stood still.
            if (item.gain > 0 && !engine_.playing(item.voice)) start(item);
            continue;
        }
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
            item.gain,
            item.distance,
            item.inside,
            item.voice,
        });
    }
}

} // namespace oe::audio
