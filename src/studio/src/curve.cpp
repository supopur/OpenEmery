#include "oe/studio/curve.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::studio {
namespace {

using render::Quat;

float clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }

// A cubic from 0 to 1 with inner controls c1, c2, and its derivative.
double cubic(double c1, double c2, double s) {
    const double r = 1 - s;
    return 3 * r * r * s * c1 + 3 * r * s * s * c2 + s * s * s;
}

double cubic_slope(double c1, double c2, double s) {
    const double r = 1 - s;
    return 3 * r * r * c1 + 6 * r * s * (c2 - c1) + 3 * s * s * (1 - c2);
}

// The curve parameter at which x reaches `u`; x never goes back as its controls are in 0..1.
double parameter_at(double c1, double c2, double u) {
    double lo = 0, hi = 1;
    for (int i = 0; i < 50; ++i) {
        const double mid = 0.5 * (lo + hi);
        (cubic(c1, c2, mid) < u ? lo : hi) = mid;
    }
    return 0.5 * (lo + hi);
}

// The integral of eased() from 0 to u. `bounded`: Bezier heights kept in 0..1 (the speed curve).
double eased_integral(const Key& a, const Key& b, double u) {
    switch (a.ease) {
    case Ease::Hold: return 0;
    case Ease::Linear: return u * u / 2;
    case Ease::In: return u * u * u / 3;
    case Ease::Out: return u * u - u * u * u / 3;
    case Ease::Smooth: return u * u * u - u * u * u * u / 2;
    case Ease::Bezier: break;
    }
    const double x1 = clamp01(a.out.x), x2 = clamp01(b.in.x);
    const double y1 = clamp01(a.out.y), y2 = clamp01(b.in.y);
    const double end = parameter_at(x1, x2, u);
    // y(s) x'(s) is of degree 5 in s: three-point Gauss is exact.
    const double offset = std::sqrt(0.6);
    const double nodes[3] = {0.5 - 0.5 * offset, 0.5, 0.5 + 0.5 * offset};
    const double weights[3] = {5.0 / 18, 8.0 / 18, 5.0 / 18};
    double sum = 0;
    for (int i = 0; i < 3; ++i) {
        const double s = nodes[i] * end;
        sum += weights[i] * cubic(y1, y2, s) * cubic_slope(x1, x2, s);
    }
    return sum * end;
}

// The key at or before `time`; keys must not be empty and time not before the first.
std::size_t segment_of(const std::vector<Key>& keys, double time) {
    const auto after = std::upper_bound(keys.begin(), keys.end(), time,
                                        [](double t, const Key& k) { return t < k.time; });
    return after == keys.begin() ? 0 : static_cast<std::size_t>(after - keys.begin()) - 1;
}

Vec3 vec(const Value& v) { return {v[0], v[1], v[2]}; }

// Centripetal Catmull-Rom between keys i and i + 1 at parameter u.
Value spline(const std::vector<Key>& keys, std::size_t i, float u) {
    using render::operator+;
    using render::operator-;
    using render::operator*;
    const Vec3 p1 = vec(keys[i].value), p2 = vec(keys[i + 1].value);
    const Vec3 p0 = i > 0 ? vec(keys[i - 1].value) : p1 * 2.0f - p2;
    const Vec3 p3 = i + 2 < keys.size() ? vec(keys[i + 2].value) : p2 * 2.0f - p1;
    const float t01 = std::sqrt(render::length(p1 - p0));
    const float t12 = std::sqrt(render::length(p2 - p1));
    const float t23 = std::sqrt(render::length(p3 - p2));
    constexpr float kTiny = 1e-3f;
    if (t12 < kTiny) {
        const Vec3 p = p1 + (p2 - p1) * u;
        return {p.x, p.y, p.z, 0};
    }
    const Vec3 chord = p2 - p1;
    Vec3 m1 = chord, m2 = chord;
    if (t01 >= kTiny) {
        m1 = chord + ((p1 - p0) * (1 / t01) - (p2 - p0) * (1 / (t01 + t12))) * t12;
    }
    if (t23 >= kTiny) {
        m2 = chord + ((p3 - p2) * (1 / t23) - (p3 - p1) * (1 / (t12 + t23))) * t12;
    }
    const float u2 = u * u, u3 = u2 * u;
    const Vec3 p = p1 * (2 * u3 - 3 * u2 + 1) + m1 * (u3 - 2 * u2 + u) + p2 * (-2 * u3 + 3 * u2) +
                   m2 * (u3 - u2);
    return {p.x, p.y, p.z, 0};
}

float dot4(Quat a, Quat b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
Quat negated(Quat q) { return {-q.x, -q.y, -q.z, -q.w}; }
Quat conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
Quat near_to(Quat q, Quat to) { return dot4(q, to) < 0 ? negated(q) : q; }

Vec3 quat_log(Quat q) {
    const float s = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
    if (s < 1e-6f) return {q.x, q.y, q.z};
    const float k = std::atan2(s, q.w) / s;
    return {q.x * k, q.y * k, q.z * k};
}

Quat quat_exp(Vec3 v) {
    const float a = render::length(v);
    if (a < 1e-6f) return render::unit({v.x, v.y, v.z, 1});
    const float k = std::sin(a) / a;
    return {v.x * k, v.y * k, v.z * k, std::cos(a)};
}

// Slerp without picking a side: squad's inner blends must not flip.
Quat blend(Quat a, Quat b, float t) {
    const float c = std::clamp(dot4(a, b), -1.0f, 1.0f);
    float ka = 1 - t, kb = t;
    if (c < 0.9995f && c > -0.9995f) {
        const float theta = std::acos(c);
        const float s = std::sin(theta);
        ka = std::sin((1 - t) * theta) / s;
        kb = std::sin(t * theta) / s;
    }
    return render::unit({ka * a.x + kb * b.x, ka * a.y + kb * b.y, ka * a.z + kb * b.z, ka * a.w + kb * b.w});
}

Quat quat_of(const Value& v) { return render::unit({v[0], v[1], v[2], v[3]}); }

// The inner control of squad at key q with neighbours before and after.
Quat inner(Quat before, Quat q, Quat after) {
    const Quat inv = conjugate(q);
    const Vec3 a = quat_log(inv * after), b = quat_log(inv * before);
    return render::unit(q * quat_exp({-(a.x + b.x) / 4, -(a.y + b.y) / 4, -(a.z + b.z) / 4}));
}

Value squad(const std::vector<Key>& keys, std::size_t i, float u) {
    const Quat q1 = quat_of(keys[i].value);
    const Quat q2 = near_to(quat_of(keys[i + 1].value), q1);
    const Quat q0 = i > 0 ? near_to(quat_of(keys[i - 1].value), q1) : q1;
    const Quat q3 = i + 2 < keys.size() ? near_to(quat_of(keys[i + 2].value), q2) : q2;
    const Quat s1 = inner(q0, q1, q2), s2 = inner(q1, q2, q3);
    const Quat r = blend(blend(q1, q2, u), blend(s1, s2, u), 2 * u * (1 - u));
    return {r.x, r.y, r.z, r.w};
}

// The slope (change per second) of component `c` at key i of a smooth curve: continuous over the keys,
// zero at the ends, never past a key's value (Fritsch-Carlson).
double slope_at(const std::vector<Key>& keys, std::size_t i, std::size_t c) {
    if (i == 0 || i + 1 >= keys.size() || keys[i - 1].ease == Ease::Hold || keys[i].ease == Ease::Hold) {
        return 0;
    }
    const double before = keys[i].time - keys[i - 1].time, after = keys[i + 1].time - keys[i].time;
    if (before <= 0 || after <= 0) return 0;
    const double a = (static_cast<double>(keys[i].value[c]) - static_cast<double>(keys[i - 1].value[c])) / before;
    const double b = (static_cast<double>(keys[i + 1].value[c]) - static_cast<double>(keys[i].value[c])) / after;
    if (a * b <= 0) return 0;
    const double w1 = 2 * after + before, w2 = after + 2 * before;
    return (w1 + w2) / (w1 / a + w2 / b);
}

// Four keys around a segment in a space where they blend straight: logarithms, the short way round.
Value glide(const std::vector<Key>& keys, std::size_t i, ValueKind kind, float u) {
    const std::size_t first = i > 0 ? i - 1 : 0, last = std::min(i + 2, keys.size() - 1);
    bool logs = kind == ValueKind::Log;
    for (std::size_t k = first; k <= last; ++k) logs = logs && keys[k].value[0] > 0;
    std::vector<Key> near(keys.begin() + static_cast<std::ptrdiff_t>(first),
                          keys.begin() + static_cast<std::ptrdiff_t>(last) + 1);
    for (std::size_t k = 0; k < near.size(); ++k) {
        Value& v = near[k].value;
        if (logs) {
            v[0] = std::log(v[0]);
        } else if (k > 0 && kind == ValueKind::Azimuth) {
            v[0] = near[k - 1].value[0] + std::remainder(v[0] - near[k - 1].value[0], 360.0f);
        } else if (kind == ValueKind::Rotation) {
            Quat q = quat_of(v);
            if (k > 0) q = near_to(q, quat_of(near[k - 1].value));
            v = {q.x, q.y, q.z, q.w};
        }
    }
    const std::size_t at = i - first;
    const double h = near[at + 1].time - near[at].time;
    const double s = static_cast<double>(u), s2 = s * s, s3 = s2 * s;
    Value out{};
    for (std::size_t c = 0; c < out.size(); ++c) {
        const double from = static_cast<double>(near[at].value[c]);
        const double to = static_cast<double>(near[at + 1].value[c]);
        out[c] = static_cast<float>(from * (2 * s3 - 3 * s2 + 1) + to * (3 * s2 - 2 * s3) +
                                    h * (slope_at(near, at, c) * (s3 - 2 * s2 + s) +
                                         slope_at(near, at + 1, c) * (s3 - s2)));
    }
    if (logs) out[0] = std::exp(out[0]);
    if (kind == ValueKind::Rotation) {
        const Quat q = quat_of(out);
        out = {q.x, q.y, q.z, q.w};
    }
    return out;
}

float speed_of(const Key& k) { return std::clamp(k.value[0], 0.0f, 16.0f); }

// The integral from the first key to `time`.
double from_first(const std::vector<Key>& keys, double time) {
    if (time <= keys.front().time) {
        return speed_of(keys.front()) * (time - keys.front().time);
    }
    double sum = 0;
    for (std::size_t i = 0; i + 1 < keys.size(); ++i) {
        const Key &a = keys[i], &b = keys[i + 1];
        const double h = b.time - a.time;
        if (h <= 0) continue;
        const double u = std::min((time - a.time) / h, 1.0);
        const double va = speed_of(a), vb = speed_of(b);
        sum += h * (va * u + (vb - va) * eased_integral(a, b, u));
        if (time <= b.time) return sum;
    }
    return sum + speed_of(keys.back()) * (time - keys.back().time);
}

} // namespace

float eased(const Key& a, const Key& b, float u) {
    u = clamp01(u);
    switch (a.ease) {
    case Ease::Hold: return u < 1 ? 0.0f : 1.0f;
    case Ease::Linear: return u;
    case Ease::In: return u * u;
    case Ease::Out: return u * (2 - u);
    case Ease::Smooth: return u * u * (3 - 2 * u);
    case Ease::Bezier: break;
    }
    const double s = parameter_at(clamp01(a.out.x), clamp01(b.in.x), u);
    return static_cast<float>(cubic(a.out.y, b.in.y, s));
}

std::optional<Value> sample(const Track& track, ValueKind kind, double time) {
    const std::vector<Key>& keys = track.keys;
    if (keys.empty()) return std::nullopt;
    if (time <= keys.front().time) return keys.front().value;
    if (time >= keys.back().time) return keys.back().value;
    const std::size_t i = segment_of(keys, time);
    const Key &a = keys[i], &b = keys[i + 1];
    const double h = b.time - a.time;
    if (h <= 0 || kind == ValueKind::Step) return a.value;
    if (a.ease == Ease::Smooth) return glide(keys, i, kind, static_cast<float>((time - a.time) / h));
    const float e = eased(a, b, static_cast<float>((time - a.time) / h));
    if (a.ease == Ease::Hold) return a.value;
    if (kind == ValueKind::Position) return spline(keys, i, e);
    if (kind == ValueKind::Rotation) return squad(keys, i, e);
    Value out{};
    for (std::size_t c = 0; c < out.size(); ++c) {
        const float from = a.value[c], to = b.value[c];
        if (kind == ValueKind::Log && from > 0 && to > 0) {
            out[c] = std::exp(std::log(from) + (std::log(to) - std::log(from)) * e);
        } else if (kind == ValueKind::Azimuth) {
            out[c] = from + std::remainder(to - from, 360.0f) * e;
        } else {
            out[c] = from + (to - from) * e;
        }
    }
    return out;
}

void insert_key(Track& track, const Key& key) {
    auto at = std::lower_bound(track.keys.begin(), track.keys.end(), key.time - kSameTime,
                               [](const Key& k, double t) { return k.time < t; });
    if (at != track.keys.end() && std::abs(at->time - key.time) <= kSameTime) {
        *at = key;
    } else {
        track.keys.insert(at, key);
    }
}

bool erase_key(Track& track, double time) {
    for (auto it = track.keys.begin(); it != track.keys.end(); ++it) {
        if (std::abs(it->time - time) <= kSameTime) {
            track.keys.erase(it);
            return true;
        }
    }
    return false;
}

double speed_at(const Track& speed, double time) {
    if (speed.keys.empty()) return 1;
    const std::vector<Key>& keys = speed.keys;
    if (time <= keys.front().time) return speed_of(keys.front());
    if (time >= keys.back().time) return speed_of(keys.back());
    const std::size_t i = segment_of(keys, time);
    Key a = keys[i], b = keys[i + 1];
    a.out.y = clamp01(a.out.y); // as in the integral
    b.in.y = clamp01(b.in.y);
    const double e = eased(a, b, static_cast<float>((time - a.time) / (b.time - a.time)));
    return speed_of(a) + (speed_of(b) - speed_of(a)) * e;
}

double speed_integral(const Track& speed, double time) {
    if (speed.keys.empty()) return time;
    return from_first(speed.keys, time) - from_first(speed.keys, 0);
}

std::optional<double> time_of_integral(const Track& speed, double distance) {
    if (distance <= 0) return 0.0;
    double hi = 1;
    while (speed_integral(speed, hi) < distance) {
        if (hi > 1e7) return std::nullopt;
        hi *= 2;
    }
    double lo = 0;
    for (int i = 0; i < 80; ++i) {
        const double mid = 0.5 * (lo + hi);
        (speed_integral(speed, mid) < distance ? lo : hi) = mid;
    }
    return hi;
}

} // namespace oe::studio
