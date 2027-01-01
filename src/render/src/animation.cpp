#include "oe/render/animation.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>

namespace oe::render {
namespace {

bool equal_ascii_ci(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) ==
                      std::tolower(static_cast<unsigned char>(y));
           });
}

} // namespace

Mat4 PartTrack::sample(float phase) const {
    return sample_part(keys, phase) * to_local;
}

Mat4 sample_part(std::span<const PartKey> keys, float phase) {
    if (keys.empty() || !std::isfinite(phase))
        return {};
    const float frame = std::clamp(phase, 0.f, 1.f) * static_cast<float>(keys.size() - 1);
    const auto i = std::min(static_cast<std::size_t>(frame), keys.size() - 1);
    const auto& a = keys[i];
    const auto& b = keys[std::min(i + 1, keys.size() - 1)];
    const float t = frame - static_cast<float>(i);
    const Vec3 scale = a.scale + (b.scale - a.scale) * t;
    return interpolate_rigid(a.rigid, b.rigid, t) * scaled_affine({}, {}, scale);
}

Mat4 turn_monitor(const Mat4& mount, std::optional<Vec3> target, float dt, float& yaw) {
    constexpr float tau = 2 * std::numbers::pi_v<float>;
    float desired = 0;
    if (target) {
        const Vec3 d = *target - transform_point(mount, {});
        if (d.x * d.x + d.y * d.y > 1) {
            desired = std::atan2(d.y, d.x) - std::atan2(mount.m[1][0], mount.m[0][0]);
        }
    }
    const float step = tau * std::max(0.f, dt);
    const float delta = std::remainder(desired - yaw, tau);
    yaw = std::abs(delta) <= step ? std::remainder(desired, tau)
                                  : std::remainder(yaw + std::copysign(step, delta), tau);
    // Rotate the basis only, leaving the mount at its authored position.
    Mat4 pose = mount;
    const float c = std::cos(yaw), s = std::sin(yaw);
    for (int i = 0; i < 3; ++i) {
        pose.m[0][i] = c * mount.m[0][i] - s * mount.m[1][i];
        pose.m[1][i] = s * mount.m[0][i] + c * mount.m[1][i];
    }
    return pose;
}

Vec3 monitor_tip(std::span<const Vertex> vertices) {
    if (vertices.empty()) return {};
    // The outlet is the centre of the forward rim (+X in the attachment mesh).
    Vec3 lo = vertices.front().position, hi = lo;
    for (const auto& v : vertices) {
        const Vec3 p = v.position;
        if (p.x > hi.x) {
            lo = hi = p;
        } else if (p.x == hi.x) {
            lo.y = std::min(lo.y, p.y);
            lo.z = std::min(lo.z, p.z);
            hi.y = std::max(hi.y, p.y);
            hi.z = std::max(hi.z, p.z);
        }
    }
    return (lo + hi) * 0.5f;
}

std::vector<int> match_tracks(const std::vector<model::MeshBone>& bones, const model::AnimationClip& clip) {
    std::vector<int> out(bones.size(), -1);
    for (std::size_t b = 0; b < bones.size(); ++b) {
        for (std::size_t t = 0; t < clip.tracks.size(); ++t) {
            if (equal_ascii_ci(bones[b].name, clip.tracks[t].bone)) {
                out[b] = static_cast<int>(t);
                break;
            }
        }
    }
    return out;
}

double clip_duration_ms(const model::AnimationClip& clip) {
    return clip.key_times_ms.empty() ? 0.0 : static_cast<double>(clip.key_times_ms.back());
}

void sample_clip(const model::AnimationClip& clip, std::span<const int> track_of_bone, double time_ms,
                 std::vector<Mat4>& local) {
    const auto& keys = clip.key_times_ms;
    if (keys.empty()) {
        return;
    }
    // Key a at or before the time, key b after it.
    std::size_t a = 0;
    std::size_t b = 0;
    float t = 0;
    if (time_ms >= static_cast<double>(keys.back())) {
        a = b = keys.size() - 1;
    } else if (time_ms > 0) {
        const auto it = std::upper_bound(keys.begin(), keys.end(), time_ms, [](double v, std::uint32_t k) {
            return v < static_cast<double>(k);
        });
        b = static_cast<std::size_t>(it - keys.begin());
        a = b - 1;
        const double span = static_cast<double>(keys[b]) - static_cast<double>(keys[a]);
        t = span > 0 ? static_cast<float>((time_ms - static_cast<double>(keys[a])) / span) : 0.0f;
    }
    for (std::size_t bone = 0; bone < track_of_bone.size() && bone < local.size(); ++bone) {
        const int ti = track_of_bone[bone];
        if (ti < 0 || static_cast<std::size_t>(ti) >= clip.tracks.size()) {
            continue;
        }
        const auto& m = clip.tracks[static_cast<std::size_t>(ti)].local_transforms;
        if (b >= m.size()) {
            continue;
        }
        local[bone] = interpolate_rigid(m[a], m[b], t);
    }
}

std::vector<std::uint32_t> bone_order(const std::vector<model::MeshBone>& bones) {
    const std::size_t n = bones.size();
    std::vector<std::uint32_t> order;
    order.reserve(n);
    std::vector<std::uint8_t> state(n, 0); // 0 = todo, 1 = in progress, 2 = done
    // Iterative depth-first resolution: parents may come after their children.
    std::vector<std::size_t> stack;
    for (std::size_t i = 0; i < n; ++i) {
        stack.push_back(i);
        while (!stack.empty()) {
            const std::size_t b = stack.back();
            if (state[b] == 2) {
                stack.pop_back();
                continue;
            }
            const std::int32_t p = bones[b].parent;
            const bool valid_parent = p >= 0 && static_cast<std::size_t>(p) < n;
            const auto pi = static_cast<std::size_t>(p);
            if (valid_parent && state[pi] == 0) {
                state[b] = 1;
                stack.push_back(pi);
                continue;
            }
            // A parent still in progress means a cycle in broken data: b is treated as a
            // root by pose_bones, because its parent comes later in the order.
            order.push_back(static_cast<std::uint32_t>(b));
            state[b] = 2;
            stack.pop_back();
        }
    }
    return order;
}

void pose_bones(const std::vector<model::MeshBone>& bones, std::span<const std::uint32_t> order,
                std::span<const Mat4> local, std::span<Mat4> world, std::vector<std::uint8_t>& done) {
    const std::size_t n = std::min(bones.size(), world.size());
    done.assign(n, 0);
    for (const std::uint32_t b : order) {
        if (b >= n) {
            continue;
        }
        const Mat4 l = b < local.size() ? local[b] : Mat4{};
        const std::int32_t p = bones[b].parent;
        const bool parent_ready =
            p >= 0 && static_cast<std::size_t>(p) < n && done[static_cast<std::size_t>(p)];
        world[b] = parent_ready ? world[static_cast<std::size_t>(p)] * l : l;
        done[b] = 1;
    }
}

std::vector<Mat4> bone_world_transforms(const std::vector<model::MeshBone>& bones,
                                        std::span<const Mat4> local) {
    std::vector<Mat4> world(bones.size());
    std::vector<std::uint8_t> done;
    pose_bones(bones, bone_order(bones), local, world, done);
    return world;
}

int find_bone(const std::vector<model::MeshBone>& bones, std::string_view name) {
    for (std::size_t b = 0; b < bones.size(); ++b) {
        const std::string& n = bones[b].name;
        const auto same = [](char x, char y) {
            return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
        };
        if (n.size() == name.size() && std::equal(n.begin(), n.end(), name.begin(), same)) {
            return static_cast<int>(b);
        }
    }
    return -1;
}

std::vector<std::uint8_t> upper_body_mask(const std::vector<model::MeshBone>& bones) {
    std::vector<std::uint8_t> mask(bones.size(), 0);
    const int root = find_bone(bones, "spine_2");
    if (root < 0) {
        return mask;
    }
    // A bone is in the upper body if spine_2 is among its ancestors (or it is spine_2).
    for (std::size_t b = 0; b < bones.size(); ++b) {
        std::int32_t at = static_cast<std::int32_t>(b);
        for (std::size_t guard = 0; at >= 0 && guard <= bones.size(); ++guard) {
            if (at == root) {
                mask[b] = 1;
                break;
            }
            const std::int32_t p = bones[static_cast<std::size_t>(at)].parent;
            at = p >= 0 && static_cast<std::size_t>(p) < bones.size() ? p : -1;
        }
    }
    return mask;
}

namespace {

// Model-space transform of bone b from parent-relative ones (walks up the parents; no allocation).
Mat4 chain_world(const std::vector<model::MeshBone>& bones, std::span<const Mat4> local, std::size_t b) {
    Mat4 w = local[b];
    std::int32_t p = bones[b].parent;
    for (std::size_t guard = 0; p >= 0 && static_cast<std::size_t>(p) < local.size() && guard < bones.size();
         ++guard) { // the guard stops a parent cycle in broken data
        w = local[static_cast<std::size_t>(p)] * w;
        p = bones[static_cast<std::size_t>(p)].parent;
    }
    return w;
}

} // namespace

void layer_upper_body(const std::vector<model::MeshBone>& bones, std::span<const std::uint8_t> mask,
                      std::span<const Mat4> upper, float yaw, std::span<Mat4> base) {
    const std::size_t n = std::min({bones.size(), mask.size(), upper.size(), base.size()});
    if (n != bones.size()) {
        return; // not one entry per bone: leave the base pose
    }
    const bool same = upper.data() == base.data();
    const Mat4 turn = matrix_from(axis_angle({0, 0, 1}, yaw), {0, 0, 0});
    for (std::size_t b = 0; b < n; ++b) {
        if (!mask[b]) {
            continue;
        }
        const std::int32_t p = bones[b].parent;
        const bool root = p < 0 || static_cast<std::size_t>(p) >= n || !mask[static_cast<std::size_t>(p)];
        if (!root) {
            if (!same) {
                base[b] = upper[b];
            }
            continue;
        }
        // The joint stays where the base pose has it; the orientation comes from the upper pose.
        const bool has_parent = p >= 0 && static_cast<std::size_t>(p) < n;
        const Mat4 parent_world = has_parent ? chain_world(bones, base, static_cast<std::size_t>(p)) : Mat4{};
        const Mat4 joint = parent_world * base[b];
        Mat4 world = turn * chain_world(bones, upper, b);
        for (int r = 0; r < 3; ++r) {
            world.m[static_cast<std::size_t>(r)][3] = joint.m[static_cast<std::size_t>(r)][3];
        }
        base[b] = inverse_rigid(parent_world) * world;
    }
}

void blend_poses(std::span<const Mat4> from, float t, std::span<Mat4> to) {
    const std::size_t n = std::min(from.size(), to.size());
    const float w = std::clamp(t, 0.0f, 1.0f);
    if (w >= 1) {
        return;
    }
    for (std::size_t b = 0; b < n; ++b) {
        to[b] = interpolate_rigid(from[b], to[b], w);
    }
}

void skin(const model::Mesh& mesh, std::span<const Mat4> bone_world, std::vector<Vertex>& vertices) {
    const std::size_t n = std::min(mesh.skin.size(), vertices.size());
    for (std::size_t i = 0; i < n; ++i) {
        const auto& influences = mesh.skin[i];
        if (influences.empty()) {
            continue;
        }
        Vec3 p{};
        Vec3 nrm{};
        float total = 0;
        for (const auto& inf : influences) {
            if (inf.bone >= bone_world.size()) {
                continue;
            }
            const Mat4& m = bone_world[inf.bone];
            p = p + transform_point(m, inf.local_position) * inf.weight;
            nrm = nrm + transform_direction(m, inf.local_normal) * inf.weight;
            total += inf.weight;
        }
        if (total <= 0) {
            continue;
        }
        vertices[i].position = p * (1.0f / total);
        vertices[i].normal = normalize(nrm);
    }
}

bool follows_object_animation(const model::Mesh& mesh, bool named_attachment,
                              const model::RotorAnimations& rotor, std::int64_t child) {
    return child >= 0 || !named_attachment || std::ranges::any_of(mesh.morph_animations, [&](const auto& clip) {
        return !clip.keys.empty() && equal_ascii_ci(clip.name, rotor.loop);
    });
}

MorphPose morph_pose_sample(const model::MorphAnimation& clip, double phase, bool loop) {
    if (clip.keys.empty() || !std::isfinite(phase)) return {};
    const double duration = morph_duration_ms(clip);
    if (loop) {
        // Use a separate range of keys for looping samples. Keep motion smooth
        // without caching unbounded numbers of modded frames.
        const int steps = static_cast<int>(std::clamp(duration / 16, 60.0, 600.0));
        const double cycle = std::fmod(std::max(0.0, phase), 1.0);
        const int frame = static_cast<int>(std::lround(steps * cycle)) % steps;
        return {-1 - frame, duration * frame / steps};
    }
    // Steps of at most 8 ms, whatever the length: a ladder's supports take many seconds, and a fixed
    // number of steps shows as jerks.
    const double span = duration - clip.keys.back().duration_ms;
    const int steps = static_cast<int>(std::clamp(std::ceil(span / 8), 30.0, 4000.0));
    const int frame = static_cast<int>(std::lround(steps * std::clamp(phase, 0.0, 1.0)));
    return {frame, span * frame / steps};
}

double morph_duration_ms(const model::MorphAnimation& animation) {
    double d = 0;
    for (const auto& k : animation.keys) {
        d += k.duration_ms;
    }
    return d;
}

void apply_morph(const model::Mesh& mesh, const model::MorphAnimation& animation, double time_ms,
                 std::vector<Vertex>& vertices) {
    MorphScratch scratch;
    apply_morph(mesh, animation, time_ms, vertices, scratch);
}

void apply_morph(const model::Mesh& mesh, const model::MorphAnimation& animation, double time_ms,
                 std::vector<Vertex>& vertices, MorphScratch& scratch) {
    const std::size_t n = std::min(mesh.vertices.size(), vertices.size());
    for (std::size_t i = 0; i < n; ++i) {
        vertices[i].position = mesh.vertices[i].position;
        vertices[i].normal = mesh.vertices[i].normal;
    }
    const auto& keys = animation.keys;
    if (keys.empty()) {
        return;
    }
    const double total = morph_duration_ms(animation);
    double t = total > 0 ? std::fmod(std::max(0.0, time_ms), total) : 0.0;
    std::size_t a = 0;
    while (a + 1 < keys.size() && t >= keys[a].duration_ms) {
        t -= keys[a].duration_ms;
        ++a;
    }
    const std::size_t b = (a + 1) % keys.size();
    const float w =
        keys[a].duration_ms > 0 ? static_cast<float>(std::min(1.0, t / keys[a].duration_ms)) : 0.0f;

    // Offsets and normals of both keys, blended.
    std::vector<Vec3>& offset = scratch.offset;
    std::vector<std::uint8_t>& touched = scratch.touched;
    offset.assign(n, Vec3{});
    touched.assign(n, 0);
    std::vector<Vec3>& turned = scratch.normal;
    turned.assign(n, Vec3{});
    auto add = [&](const model::MorphKey& key, float weight) {
        for (const auto& mv : key.vertices) {
            if (mv.vertex >= n) {
                continue;
            }
            offset[mv.vertex] = offset[mv.vertex] + mv.position_offset * weight;
            touched[mv.vertex] = 1;
            // A vertex that only one key moves keeps its rest normal's share of the other.
            turned[mv.vertex] = turned[mv.vertex] + (mv.normal - mesh.vertices[mv.vertex].normal) * weight;
        }
    };
    add(keys[a], 1 - w);
    add(keys[b], w);
    for (std::size_t i = 0; i < n; ++i) {
        if (touched[i]) {
            vertices[i].position = vertices[i].position + offset[i];
            const Vec3 normal = vertices[i].normal + turned[i];
            const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
            // Opposite normals cancel halfway: the nearer key's then.
            if (length > 0.05f) {
                vertices[i].normal = normal * (1 / length);
            }
        }
    }
}

} // namespace oe::render
