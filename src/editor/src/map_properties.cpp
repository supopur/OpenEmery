#include "oe/editor/map_properties.hpp"

#include "oe/editor/entity_edit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace oe::editor {
namespace {

const std::vector<ConditionCounter> kCounters = [] {
    std::vector<ConditionCounter> out = {
        {"objects", "Objects", "Things"},
        {"persons", "Persons", "Things"},
        {"civilians", "Civilians", "Things"},
        {"squads", "Squad members", "Things"},
        {"drowning", "Drowning persons", "Things"},
        {"gangsters", "Gangsters", "Things"},
        {"animals", "Animals", "Things"},
        {"vehicles", "Vehicles", "Things"},
        {"squad_vehicles", "Squad vehicles", "Things"},
        {"houses", "Houses", "Things"},
        {"houses_burning", "Burning houses", "Fire"},
        {"houses_burnt", "Burnt houses", "Fire"},
        {"objects_burning", "Burning objects", "Fire"},
        {"objects_burnt", "Burnt objects", "Fire"},
        {"vehicles_exploded", "Exploded vehicles", "Fire"},
    };
    struct Group {
        const char* id;
        const char* label;
    };
    constexpr Group kGroups[] = {{"civilians", "civilians"}, {"squads", "squad members"},
                                 {"gangsters", "gangsters"}, {"animals", "animals"},
                                 {"persons", "all persons"}};
    // The texts are kept for the table's life: the counters point at them.
    static std::vector<std::string> texts;
    texts.reserve(256); // the counters point into these strings: no growing later
    const auto add = [&](const char* kind_id, const char* kind_label, const char* group_name, const Group& g) {
        texts.push_back(std::string(kind_id) + "_" + g.id);
        const std::string& id = texts.back();
        texts.push_back(std::string(kind_label) + " " + g.label);
        out.push_back({id.c_str(), texts.back().c_str(), group_name});
    };
    for (const Group& g : kGroups) {
        add("injured", "Injured", "Injured", g);
    }
    for (const Group& g : kGroups) {
        add("dead", "Dead", "Dead", g);
    }
    for (const Group& g : kGroups) {
        add("contaminated", "Contaminated", "Contaminated", g);
    }
    for (const Group& g : kGroups) {
        add("total_deaths", "Deaths so far:", "Totals", g);
    }
    for (const Group& g : kGroups) {
        add("total_injuries", "Injuries so far:", "Totals", g);
    }
    return out;
}();

const std::vector<const char*> kComparisons = {"==", "!=", "<", "<=", ">", ">="};

double polygon_area(const std::vector<Vec3>& p) {
    double sum = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Vec3 &a = p[i], &b = p[(i + 1) % p.size()];
        sum += static_cast<double>(a.x) * b.y - static_cast<double>(b.x) * a.y;
    }
    return sum / 2;
}

} // namespace

const std::vector<ConditionCounter>& condition_counters() {
    return kCounters;
}

const ConditionCounter* find_counter(const std::string& id) {
    const auto it = std::find_if(kCounters.begin(), kCounters.end(), [&](const ConditionCounter& c) { return id == c.id; });
    return it == kCounters.end() ? nullptr : &*it;
}

const std::vector<const char*>& comparisons() {
    return kComparisons;
}

bool compare(const std::string& comparison, float counted, float value) {
    if (comparison == "==") {
        return counted == value;
    }
    if (comparison == "!=") {
        return counted != value;
    }
    if (comparison == "<") {
        return counted < value;
    }
    if (comparison == "<=") {
        return counted <= value;
    }
    if (comparison == ">") {
        return counted > value;
    }
    if (comparison == ">=") {
        return counted >= value;
    }
    return false;
}

model::MapPolygon terrain_boundary(const model::Heightfield& t) {
    const float x0 = t.origin.x, y0 = t.origin.y;
    const float x1 = x0 + t.spacing * static_cast<float>(t.width > 0 ? t.width - 1 : 0);
    const float y1 = y0 + t.spacing * static_cast<float>(t.height > 0 ? t.height - 1 : 0);
    model::MapPolygon p;
    p.points = {{x0, y0, 0}, {x1, y0, 0}, {x1, y1, 0}, {x0, y1, 0}};
    p.bounds = Aabb{{x0, y0, 0}, {x1, y1, 0}};
    return p;
}

std::optional<model::MapPolygon> inset_polygon(const model::MapPolygon& polygon, float distance) {
    const std::vector<Vec3>& p = polygon.points;
    const std::size_t n = p.size();
    if (n < 3) {
        return std::nullopt;
    }
    // Counter-clockwise: the inside is on the left of each edge.
    const double sign = polygon_area(p) >= 0 ? 1.0 : -1.0;
    std::vector<std::pair<double, double>> normal(n); // of the edge i to i + 1, pointing inwards
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3 &a = p[i], &b = p[(i + 1) % n];
        const double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
        if (len < 1e-6) {
            return std::nullopt;
        }
        normal[i] = {-dy / len * sign, dx / len * sign};
    }
    model::MapPolygon out;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& before = normal[(i + n - 1) % n];
        const auto& after = normal[i];
        const double dot = before.first * after.first + before.second * after.second;
        if (dot < -0.99) {
            return std::nullopt; // a spike
        }
        const double k = distance / (1 + dot);
        out.points.push_back({static_cast<float>(p[i].x + (before.first + after.first) * k),
                              static_cast<float>(p[i].y + (before.second + after.second) * k), p[i].z});
    }
    // What was pulled in too far has turned inside out.
    if (polygon_area(out.points) * sign <= 0 || (distance > 0 && std::abs(polygon_area(out.points)) >= std::abs(polygon_area(p)))) {
        return std::nullopt;
    }
    if (self_intersects(out.points)) {
        return std::nullopt;
    }
    out.bounds = box_of(out.points);
    return out;
}

std::vector<std::string> settings_problems(const MapSettings& s) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < s.boundaries.size(); ++i) {
        if (s.boundaries[i].points.size() < 3) {
            out.push_back(std::string(i == 0 ? "The outer" : "The inner") + " boundary needs at least 3 points");
        }
    }
    if (s.boundaries.size() == 2 && s.boundaries[0].points.size() >= 3 && s.boundaries[1].points.size() >= 3) {
        for (const Vec3& v : s.boundaries[1].points) {
            if (!inside_polygon(s.boundaries[0].points, v.x, v.y)) {
                out.push_back("The inner boundary leaves the outer one");
                break;
            }
        }
    }
    if (s.scoring.budget < 0) {
        out.push_back("The budget is negative");
    }
    for (std::size_t i = 0; i < s.conditions.size(); ++i) {
        const model::MapCondition& c = s.conditions[i];
        const std::string where = "Condition " + std::to_string(i + 1) + ": ";
        if (!find_counter(c.counter)) {
            out.push_back(where + "no such counter '" + c.counter + "'");
        }
        if (std::find_if(kComparisons.begin(), kComparisons.end(), [&](const char* k) { return c.comparison == k; }) ==
            kComparisons.end()) {
            out.push_back(where + "no such comparison '" + c.comparison + "'");
        }
    }
    return out;
}

std::string time_text(double seconds) {
    const int minutes = static_cast<int>(std::floor(std::fmod(seconds, 86400.0) / 60 + 0.5)) % 1440;
    char text[16];
    std::snprintf(text, sizeof text, "%02d:%02d", (minutes + 1440) % 1440 / 60, (minutes + 1440) % 60);
    return text;
}

bool parse_time(const std::string& text, double& seconds) {
    int h = 0, m = 0;
    char extra = 0;
    if (std::sscanf(text.c_str(), "%d:%d%c", &h, &m, &extra) != 2 || h < 0 || h > 23 || m < 0 || m > 59) {
        return false;
    }
    seconds = h * 3600.0 + m * 60.0;
    return true;
}

} // namespace oe::editor
