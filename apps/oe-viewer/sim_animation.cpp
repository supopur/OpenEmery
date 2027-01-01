#include "sim_view.hpp"
#include "sim_view_common.hpp"
#include "contamination_view.hpp"
#include "oe/model/unit.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"
#include "oe/render/person_pose.hpp"
#include "oe/sim/treatment.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cmath>

namespace oe::viewer {
using namespace oe::render; // vector operators

using detail::include_pick_box;
using detail::include_pick_point;

namespace {
// Use the same positions and four weights as the GPU's skinned vertex shader.
void include_posed_vertices(Aabb& bounds, const render::RenderMesh& mesh, std::span<const Mat4> bones,
                            const Mat4& local) {
    for (const auto& vertex : mesh.skinned_vertices) {
        const auto& first = vertex.influence[0];
        Vec3 point{first.x, first.y, first.z};
        if (first.w > 0) {
            point = {};
            for (std::size_t i = 0; i < render::kMaxSkinInfluences; ++i) {
                const auto& weight = vertex.influence[i];
                if (weight.w > 0 && vertex.bones[i] < bones.size()) {
                    point = point + render::transform_point(bones[vertex.bones[i]], {weight.x, weight.y, weight.z}) *
                                        weight.w;
                }
            }
        }
        include_pick_point(bounds, render::transform_point(local, point));
    }
}

} // namespace

void SimView::hold(drivers::Renderer& renderer, MapStream& stream, Scene& scene, const sim::ObjectState& person,
                   std::string_view prototype, const Mat4& hand, const Mat4& world) {
    using Phase = sim::TreatmentPhase;
    const bool treatment = !person.hand_model && person.equipment == model::kEquipEmergencyCase &&
                           person.action == static_cast<int>(sim::Action::Type::Heal) + 1;
    const auto phase = treatment ? static_cast<Phase>(person.pose.phase) : Phase::Approach;
    if (prototype.empty() || phase == Phase::ScriptedCase) return;
    Held& h = held_[person.id.value];
    h.seen = true;
    if (h.prototype != prototype) {
        if (!h.prototype.empty()) {
            stream.give_back_attachment(h.prototype, h.part, scene);
            h.prototype.clear();
        }
        auto part = stream.take_attachment(std::string(prototype), scene);
        if (!part) {
            return; // no model: tried again next frame from the loader's cache
        }
        h.part = *part;
        h.prototype = prototype;
        h.phase = 0;
    }

    if (h.phase != static_cast<std::uint8_t>(phase)) {
        h.phase = static_cast<std::uint8_t>(phase);
        h.phase_start_ms = anim_clock_ms_;
    }
    const auto& part = h.part;
    if (sim::case_on_ground(phase)) {
        // Put it on the doctor's right, with the bottom at foot level. Static
        // replacement cases also stay here while both hands treat the patient.
        Aabb bounds = detail::kEmptyPickBounds;
        include_pick_box(bounds, part.model->render.bounds, part.offset);
        // Preserve the person's model scale (e.g. 0.7 on AUBMP's crew) when leaving the hand.
        Mat4 scale;
        scale.m[0][0] = scale.m[1][1] = scale.m[2][2] = render::length(render::transform_direction(hand, {1, 0, 0}));
        const Mat4 place = world * scale * render::translation({30, -32, -bounds.min.z});
        scene.instances.set_transform(part.id, place * part.offset);
        if (!part.morph_assets) return;
        const auto find = [&](std::string_view name) -> const model::MorphAnimation* {
            for (const auto& clip : part.model->mesh.morph_animations)
                if (!clip.keys.empty() && vfs::fold_case(clip.name) == name) return &clip;
            return nullptr;
        };
        const model::MorphAnimation* clip = nullptr;
        double progress = 0;
        if (phase == Phase::Kneel || phase == Phase::Stand) {
            clip = find(phase == Phase::Kneel ? "opening" : "closing");
            if (clip) {
                const double span = render::morph_duration_ms(*clip) - clip->keys.back().duration_ms;
                progress = span > 0 ? (anim_clock_ms_ - h.phase_start_ms) / span : 1;
            }
        }
        if (!clip && (phase == Phase::Treat || phase == Phase::Kneel)) {
            clip = find("open");
            if (!clip) {
                clip = find("opening");
                progress = 1;
            }
        }
        if (clip) {
            scene.morph_pose(renderer, *part.morph_assets, part.id, *part.model, *clip, progress);
            return;
        }
    } else {
        scene.instances.set_transform(part.id, hand * part.offset);
    }
    if (part.morph_assets && scene.animated_meshes.contains(part.id)) {
        scene.instances.set_mesh(part.id, part.morph_assets->held(*part.model).mesh);
        scene.release_pose(renderer, part.id);
    }
}

// The clips of a model by name for render::PersonAnimator; folds the name into a kept buffer, so a
// lookup allocates nothing once the buffer has grown.
struct SimView::ClipLookup final : render::ClipSource {
    ClipLookup(const ModelClips& clips, const std::unordered_map<std::string, model::ClipPlayback>& playback)
        : clips_(clips), playback_(playback) {}
    const ClipRef* find(std::string_view name) const {
        if (name.empty()) {
            return nullptr;
        }
        fold(name);
        const auto it = clips_.by_name.find(key_);
        return it != clips_.by_name.end() ? &it->second : nullptr;
    }
    double clip_length(std::string_view name) const override {
        const ClipRef* c = find(name);
        return c ? c->duration_ms : -1.0;
    }
    bool clip_loops(std::string_view name) const override { return settings(name).loop; }
    float clip_speed(std::string_view name) const override { return settings(name).speed; }

private:
    model::ClipPlayback settings(std::string_view name) const {
        fold(name);
        const auto it = playback_.find(key_);
        return it == playback_.end() ? model::ClipPlayback{} : it->second;
    }
    void fold(std::string_view name) const {
        key_.assign(name);
        for (char& c : key_) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
    }
    const ModelClips& clips_;
    const std::unordered_map<std::string, model::ClipPlayback>& playback_;
    inline static thread_local std::string key_; // kept between frames: no allocation once grown
};

namespace {

// What the front action makes a person do, for its clip.
render::PersonActivity person_activity(const sim::ObjectState& state) {
    using T = sim::Action::Type;
    using A = render::PersonActivity;
    if (state.action == 0) {
        return A::None;
    }
    switch (static_cast<T>(state.action - 1)) {
    case T::Extinguish: return A::Extinguish;
    case T::Cool: return A::Cool;
    case T::UseEquipment: return A::UseEquipment;
    case T::Heal: return A::Heal;
    case T::Lift: return A::Lift;
    case T::UnloadPerson: return A::Unload;
    case T::EnterVehicle:
    case T::PutInVehicle: return A::EnterVehicle;
    case T::Shoot: return A::Shoot;
    case T::FistFight: return A::FistFight;
    case T::Arrest: return A::Arrest;
    case T::Throw: return A::Throw;
    case T::Order:
        switch (static_cast<sim::OrderKind>(state.pose.mode)) {
        case sim::OrderKind::Halt: // agent: the HaltType; 1 is HALT_VEHICLES
            return state.pose.agent == 1 ? A::HaltVehicles : A::HaltPersons;
        case sim::OrderKind::Redirect: return A::SendVehicle;
        case sim::OrderKind::SendPeople: return A::SendPeople;
        case sim::OrderKind::Negotiate: return A::Negotiate;
        case sim::OrderKind::AskPerson: return A::Talk;
        default: return A::None;
        }
    default: return A::None;
    }
}

} // namespace

std::optional<Mat4> SimView::animate_part(drivers::Renderer& renderer, Scene& scene, const Scene::Part& part,
                                          const sim::ObjectState& state, const sim::Snapshot& snapshot,
                                          double dt_ms, const PersonContext& context, const Mat4& local,
                                          float seen_px, Aabb* pick_bounds) {
    const CpuModel& model = *part.model;
    const std::size_t bones = model.mesh.bones.size();
    const auto unposed = [&]() -> std::optional<Mat4> {
        if (pick_bounds) {
            include_pick_box(*pick_bounds, model.render.bounds, local);
        }
        return std::nullopt;
    };
    if (bones == 0 || model.animation_sets.empty() || model.bone_order.size() != bones) {
        return unposed();
    }
    // The clips that fit the skeleton, once per model.
    auto [mc_it, new_model] = model_clips_.try_emplace(&model);
    ModelClips& mc = mc_it->second;
    if (new_model) {
        mc.hand_r = render::find_bone(model.mesh.bones, "hand_r");
        mc.upper_mask = render::upper_body_mask(model.mesh.bones);
        if (std::find(mc.upper_mask.begin(), mc.upper_mask.end(), 1) == mc.upper_mask.end()) {
            mc.upper_mask.clear(); // no spine_2: no layering
        }
        for (const auto* set : model.animation_sets) {
            for (const auto& c : set->clips) {
                auto tracks = render::match_tracks(model.mesh.bones, c);
                if (std::count(tracks.begin(), tracks.end(), -1) != 0) {
                    continue;
                }
                if (mc.bind_local.empty()) { // the first clip of the most specific set is the bind pose
                    mc.bind_local.assign(bones, Mat4{});
                    render::sample_clip(c, tracks, 0, mc.bind_local);
                }
                mc.by_name.try_emplace(vfs::fold_case(c.name),
                                       ClipRef{&c, std::move(tracks), render::clip_duration_ms(c)});
            }
        }
    }
    if (mc.by_name.empty()) {
        return unposed();
    }
    auto [pa_it, new_part] = part_anims_.try_emplace(part.id);
    PartAnim& pa = pa_it->second;
    if (new_part) {
        auto palette = renderer.allocate_bones(static_cast<std::uint32_t>(bones));
        if (!palette) {
            part_anims_.erase(pa_it);
            return unposed();
        }
        pa.palette = *palette;
        scene.instances.set_bone_base(part.id, pa.palette);
    }
    if (pa.owner != state.id) {
        pa.owner = state.id;
        pa.animator = {};
        pa.posed_ms = -1;
        pa.hand.reset();
    }
    // What the person does.
    render::PersonPoseInput in;
    in.speed = context.speed;
    in.running = (state.pose.bits & sim::kPoseRunning) != 0;
    in.equipment = state.equipment;
    in.hand_prop = state.hand_model != 0;
    in.injured = (state.flags & sim::kInjured) != 0;
    in.dead = (state.flags & sim::kDead) != 0;
    in.carried = (state.flags & sim::kCarried) != 0;
    in.stretcher = (state.pose.bits & sim::kPoseStretcher) != 0;
    in.swimming = (state.pose.bits & sim::kPoseSwimming) != 0;
    in.diver = (state.pose.bits & sim::kPoseDiver) != 0;
    in.drowning = (state.pose.bits & sim::kPoseDrowning) != 0;
    if (state.patient) {
        const sim::ObjectState* p = snapshot.find(state.patient);
        in.carrying = p && (p->flags & sim::kCarried) != 0;
    }
    const sim::PoseState& pose = state.pose;
    in.led = (pose.bits & sim::kPoseLed) != 0;
    in.leading = (pose.bits & sim::kPoseLeading) != 0;
    in.aim = (pose.bits & sim::kPoseAimAt) != 0;
    in.kneel = (pose.bits & sim::kPoseKneel) != 0;
    in.light_gun = (pose.bits & sim::kPoseLightGun) != 0;
    in.hostage = (pose.bits & sim::kPoseHostage) != 0;
    in.panic = (pose.bits & sim::kPosePanic) != 0;
    in.police = (pose.bits & sim::kPosePolice) != 0;
    in.variant = state.id.value;
    in.activity = person_activity(state);
    if (context.acting) { // stands to it: the clip below, or the idle that fits what it holds
        in.speed = 0;
        in.activity = render::PersonActivity::None;
    } else if (state.animation && snapshot.animation_names && state.animation < snapshot.animation_names->size()) {
        const auto& name = (*snapshot.animation_names)[state.animation];
        if (pose.bits & sim::kPoseActionClip) {
            in.action_clip = name;
            in.loop_action = state.action == static_cast<int>(sim::Action::Type::Custom) + 1;
        } else {
            in.scripted = name;
        }
    }
    in.anim_serial = pose.anim_serial;
    const ClipLookup lookup(mc, clip_playback_);
    in.contaminated = !snapshot.contaminated.empty() && contamination_of(snapshot, state.id) != 0;
    in.coughing = in.contaminated && cough_at(state.id, snapshot.time).age * 1000 < lookup.clip_length("cough");
    render::PersonFrame f = pa.animator.update(
        in, render::PoseCounters{pose.shots, pose.blows, pose.hits, pose.throws}, dt_ms, lookup);
    bool in_scene = false;
    if (const sim::SceneActor* acting = context.acting) {
        f.upper = {};
        f.aim_upper = false;
        const auto* names = snapshot.animation_names.get();
        const std::string_view name = acting->clip && names && acting->clip < names->size()
                                          ? std::string_view{(*names)[acting->clip]}
                                          : std::string_view{};
        if (const ClipRef* clip = lookup.find(name)) {
            // Every client samples by the simulation's clock, so a crew stays in step.
            const double elapsed = std::max(0.0, (context.time - acting->start) * 1000.0);
            const double played = elapsed * lookup.clip_speed(name);
            const double time_ms = lookup.clip_loops(name) && clip->duration_ms > 0
                                       ? std::fmod(played, clip->duration_ms)
                                       : std::min(played, clip->duration_ms);
            if (pa.scene_start != acting->start || pa.scene_clip != name) {
                const bool was = pa.scene_start >= 0;
                pa.scene_from = was ? std::string_view{pa.scene_clip} : f.body.name;
                pa.scene_from_ms = was ? pa.scene_ms : f.body.time_ms;
                pa.scene_clip = name;
                pa.scene_start = acting->start;
            }
            pa.scene_ms = time_ms;
            f.body = {name, time_ms};
            f.fade_from = {pa.scene_from, pa.scene_from_ms};
            f.fade = static_cast<float>(std::min(1.0, elapsed / render::PersonAnimator::kFadeMs));
            in_scene = true;
        }
    }
    if (!in_scene) {
        pa.scene_start = -1;
    }
    const ClipRef* body = lookup.find(f.body.name);
    if (!body) {
        return unposed();
    }
    // The clips' clocks run on above; the skeleton itself is only posed as often as anyone can tell.
    const float keep_ms = render::pose_interval_ms(seen_px);
    const bool rough_pick = seen_px < 20; // the box of the resting model picks a figure this small
    if (pa.posed_ms >= 0 && anim_clock_ms_ >= pa.posed_ms && anim_clock_ms_ - pa.posed_ms < keep_ms &&
        (!pick_bounds || rough_pick)) {
        if (pick_bounds) {
            include_pick_box(*pick_bounds, model.render.bounds, local);
        }
        return pa.hand;
    }
    pa.posed_ms = anim_clock_ms_;
    pa.hand.reset();
    // The body clip, faded in over the last one; the upper body layered over it, turned to the target.
    anim_local_ = mc.bind_local;
    anim_world_.resize(bones);
    render::sample_clip(*body->clip, body->tracks, f.body.time_ms, anim_local_);
    if (const ClipRef* from = f.fade < 1 ? lookup.find(f.fade_from.name) : nullptr) {
        anim_fade_ = mc.bind_local;
        render::sample_clip(*from->clip, from->tracks, f.fade_from.time_ms, anim_fade_);
        render::blend_poses(anim_fade_, f.fade, anim_local_);
    }
    const float yaw = f.aim_upper ? context.aim_yaw : 0.0f;
    if (const ClipRef* upper = lookup.find(f.upper.name); upper && !mc.upper_mask.empty()) {
        anim_upper_ = mc.bind_local;
        render::sample_clip(*upper->clip, upper->tracks, f.upper.time_ms, anim_upper_);
        render::layer_upper_body(model.mesh.bones, mc.upper_mask, anim_upper_, yaw, anim_local_);
    } else if (yaw != 0 && !mc.upper_mask.empty()) {
        render::layer_upper_body(model.mesh.bones, mc.upper_mask, anim_local_, yaw, anim_local_);
    }
    render::pose_bones(model.mesh.bones, model.bone_order, anim_local_, anim_world_, anim_scratch_);
    renderer.update_bones(pa.palette, anim_world_);
    if (pick_bounds && rough_pick) {
        include_pick_box(*pick_bounds, model.render.bounds, local);
    } else if (pick_bounds) {
        include_posed_vertices(*pick_bounds, model.render, anim_world_, local);
    }
    if (mc.hand_r < 0) {
        return std::nullopt;
    }
    const std::string_view hand_clip =
        (!f.upper.name.empty() && !mc.upper_mask.empty()) ? f.upper.name : f.body.name;
    const auto equipment = state.hand_model ? 0u : state.equipment;
    pa.hand = anim_world_[static_cast<std::size_t>(mc.hand_r)] *
              render::hand_attachment_offset(hand_clip, equipment);
    return pa.hand;
}

Mat4 SimView::place_held(sim::ObjectId id, const sim::ObjectState& state, const sim::Snapshot& latest,
                         const sim::Snapshot& previous, float alpha, const Mat4& own, float dt,
                         float& speed) {
    auto [it, fresh] = lead_.try_emplace(id.value);
    LeadState& l = it->second;
    l.seen = true;
    if (fresh) {
        l.drawn = own;
    }
    Mat4 out = own;
    const sim::ObjectState* officer =
        (state.pose.bits & sim::kPoseLed) && state.pose.other ? latest.find(state.pose.other) : nullptr;
    if (officer && !(officer->flags & sim::kHidden)) {
        Vec3 p = officer->position;
        Mat3 r = officer->rotation;
        const sim::ObjectState* was = previous.find(state.pose.other);
        if (was && !(was->flags & sim::kHidden)) {
            sim::interpolate(*was, *officer, alpha, p, r);
        }
        Mat4 target = render::affine(r, p) * render::translation({render::kLeadForward, 0, 0});
        target.m[2][3] = own.m[2][3]; // the ground under the held person, as the simulation has it
        speed = officer->speed;
        l.held_for = l.held_for < 0 ? 0 : l.held_for + dt;
        const float t = std::clamp(l.held_for / render::kLeadBlendSeconds, 0.0f, 1.0f);
        out = t < 1 ? render::interpolate_rigid(l.drawn, target, t) : target;
    } else {
        l.held_for = -1;
    }
    l.drawn = out;
    return out;
}

} // namespace oe::viewer
