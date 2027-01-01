#include "oe/render/person_pose.hpp"
#include "oe/model/compat.hpp"

#include "oe/model/unit.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace oe::render {
namespace {

bool moving(float speed) {
    return speed > 1 || speed < -1;
}

bool gait(std::string_view clip) {
    return clip.starts_with("walk") || clip.starts_with("run");
}

bool signalling(PersonActivity activity) {
    return activity == PersonActivity::HaltPersons || activity == PersonActivity::HaltVehicles ||
           activity == PersonActivity::SendVehicle || activity == PersonActivity::SendPeople;
}

bool has(std::uint32_t equipment, std::uint32_t bit) {
    return (equipment & bit) != 0;
}

// One-shot priorities: a higher one replaces a lower one that is playing.
constexpr int kPriorityHit = 1;
constexpr int kPriorityShot = 2;
constexpr int kPriorityThrow = 3;
constexpr int kPriorityKneel = 4;
constexpr int kPriorityFall = 5;

} // namespace

bool person_kneels(const PersonPoseInput& in) {
    if (!has(in.equipment, model::kEquipRifle) || in.light_gun || moving(in.speed) || in.injured || in.dead ||
        in.carried || in.led) {
        return false;
    }
    return in.kneel || in.aim || in.activity == PersonActivity::Shoot;
}

std::span<const std::string_view> person_clips(const PersonPoseInput& in, std::span<std::string_view> out) {
    std::size_t n = 0;
    auto add = [&](std::string_view name) {
        if (n < out.size() && !name.empty()) {
            out[n++] = name;
        }
    };
    const bool move = moving(in.speed) && !signalling(in.activity);
    const bool run = in.running;
    const bool equipped = in.hand_prop || in.equipment != model::kEquipNone;
    const bool pistol = has(in.equipment, model::kEquipPistol);
    const bool rifle = has(in.equipment, model::kEquipRifle);
    if (in.swimming && !in.carried) {
        add(in.action_clip);
        if (in.scripted.starts_with("drown") || in.scripted.starts_with("swim") ||
            in.scripted.starts_with("diver")) add(in.scripted);
        if (in.injured || in.dead || in.drowning) add("drown3");
        if (in.carrying) add("swimperson");
        if (move && in.diver) add("diverswim");
        add(move ? "swim" : "swimidle");
        add("idle");
    } else if (in.dead) {
        add("unconscious01");
        add("dead"); // animals have their own skeletons and clips
    } else if (in.carried && in.stretcher) {
        add("layingwounded02"); // lying straight on its back
        add("layingwounded01");
    } else if (in.carried) {
        add(move ? "walkinjured02" : "idleinjured02");
    } else if (in.injured) {
        if (in.contaminated) {
            add("layingcont");
        }
        add("layingwounded01");
        add("unconscious01");
        add("dead");
    } else if (in.carrying) {
        if (!move && in.activity == PersonActivity::Unload) {
            add("paramedicput");
        }
        add(move ? "walkinjured" : "idleinjured");
        // A paramedic team with the casualty on its stretcher has only its own clips.
        if (move && run) {
            add("paramedicrun2");
        }
        add(move ? "walk" : "idle");
    } else if (in.led) {
        // No clip has the hands behind the back: a held person walks or stands as itself (likely).
        if (move) {
            add(run ? "run" : "walk");
            add("walk");
        } else {
            add("idle");
        }
    } else if (move) {
        if (in.leading) {
            add("arrest"); // the walk gait with both hands on the person ahead
        } else if (pistol) {
            add(run ? "rungun" : "walkgun");
        } else if (rifle) {
            add(run ? "runrifle" : "walkrifle");
        } else if (equipped) {
            const bool cutting_tool = has(in.equipment, model::kEquipShears | model::kEquipChainsaw);
            if (cutting_tool || has(in.equipment, model::kEquipJumppad | model::kEquipJackhammer)) {
                add(run ? "runequipped3" : "walkequipped3");
                if (cutting_tool) {
                    add(run ? "runequipped5" : "walkequipped2");
                }
            } else if (has(in.equipment, model::kEquipFireAxe | model::kEquipFireExtinguisher |
                                             model::kEquipStarterFlag)) {
                add(run ? "runequipped2" : "walkequipped2");
            }
            add(run ? "runequipped" : "walkequipped");
        }
        add(run ? "run" : "walk");
        add("walk");
    } else {
        add(in.action_clip);
        if (in.coughing && in.activity == PersonActivity::None && !equipped && !in.leading && !in.hostage) {
            add("cough");
        }
        const bool kneeling = person_kneels(in);
        switch (in.activity) {
        case PersonActivity::Extinguish:
        case PersonActivity::Cool:
            if (has(in.equipment, model::kEquipFireHose)) {
                add("usehose");
            } else if (has(in.equipment, model::kEquipFireExtinguisher)) {
                add("useextinguis");
            }
            break;
        case PersonActivity::UseEquipment:
            if (has(in.equipment, model::kEquipFireAxe)) {
                add("useaxe");
            } else if (has(in.equipment, model::kEquipChainsaw)) {
                add("usesaw");
            } else if (has(in.equipment, model::kEquipShears)) {
                add("usescissors");
            }
            break;
        case PersonActivity::Heal: add("treatinjured1"); break;
        case PersonActivity::Lift:
            add("paramedicget");
            add("getinjuredup");
            break;
        case PersonActivity::Unload: add("paramedicput"); break;
        case PersonActivity::EnterVehicle: add("carenter"); break;
        case PersonActivity::Shoot:
            add(rifle ? (in.light_gun ? "idlerifle" : "targetrifle") : "pistoltarget"); // light: aim layered on
            break;
        case PersonActivity::FistFight: {
            static constexpr std::array<std::string_view, 3> kFights = {"fistfight", "fistfight01",
                                                                         "fistfight02"};
            add(in.police ? "fistfightpol" : kFights[in.variant % kFights.size()]);
            add("fistfight");
            break;
        }
        case PersonActivity::Arrest:
            // Takes hold: fistfightend01 ends with both hands on the person ahead (the arrestidle
            // grip); it plays once and holds (mode 0).
            add("fistfightend01");
            add("arrestidle");
            break;
        case PersonActivity::Throw: add("throwgrenade01"); break;
        case PersonActivity::HaltPersons: add("stopperson"); break;
        case PersonActivity::HaltVehicles: add("stopvehicle"); break;
        case PersonActivity::SendVehicle: add("sendvehicle"); break;
        case PersonActivity::SendPeople: add("sendperson"); break;
        case PersonActivity::Negotiate:
            if (has(in.equipment, model::kEquipMegaphone)) {
                add("talkmegaphone");
            }
            add("talkto");
            break;
        case PersonActivity::Talk: add("talkto"); break;
        case PersonActivity::None: add(in.scripted); break;
        }
        if (in.leading) {
            add("arrestidle");
        } else if (in.hostage) {
            add("hostage_kneel");
        } else if (in.panic) {
            add("panic");
        } else if (rifle) {
            add(kneeling ? (in.aim ? "targetrifle" : "kneelrifleidle") : "idlerifle");
        } else if (pistol) {
            add(in.aim ? "pistoltarget" : "idlegun");
        } else if (has(in.equipment, model::kEquipStarterFlag)) {
            add("waveflag");
        }
        if (has(in.equipment, model::kEquipFireAxe)) {
            add("idleequipped2");
        }
        if (equipped) {
            add("idleequipped");
        }
        add("idle");
    }
    return out.first(n);
}

std::string_view person_upper_clip(const PersonPoseInput& in) {
    const bool rifle = has(in.equipment, model::kEquipRifle);
    if (!in.aim || signalling(in.activity) || !in.action_clip.empty() ||
        !(moving(in.speed) || (rifle && in.light_gun)) || in.injured || in.dead || in.carried || in.carrying ||
        in.led || in.leading) {
        return {};
    }
    return rifle ? "targetrifle" : "pistoltarget";
}

std::span<const double> fist_strikes_ms(std::string_view clip) {
    // The times the hand furthest ahead peaks (adult_anim.vmo, likely).
    static constexpr std::array<double, 3> kFistfight = {666, 1666, 2333};
    static constexpr std::array<double, 3> kFistfight01 = {833, 1999, 3333};
    static constexpr std::array<double, 3> kFistfight02 = {433, 1166, 2499};
    static constexpr std::array<double, 3> kFistfightPol = {1666, 2166, 3499};
    static constexpr std::array<double, 2> kStreetfight01 = {1333, 2999};
    static constexpr std::array<double, 3> kStreetfight02 = {666, 1333, 2166};
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    const auto is = [&](std::string_view name) {
        const auto same = [&](char a, char b) { return lower(a) == b; };
        return clip.size() == name.size() && std::equal(clip.begin(), clip.end(), name.begin(), same);
    };
    if (is("fistfight")) {
        return kFistfight;
    }
    if (is("fistfight01")) {
        return kFistfight01;
    }
    if (is("fistfight02")) {
        return kFistfight02;
    }
    if (is("fistfightpol")) {
        return kFistfightPol;
    }
    if (is("streetfight01")) {
        return kStreetfight01;
    }
    if (is("streetfight02")) {
        return kStreetfight02;
    }
    return {};
}

namespace {
// Where the cutting right hand takes the chainsaw's rear handle: this far along the saw's +X from
// its origin at the front grip, world units.
constexpr float kChainsawRearGrip = 25.0f;
} // namespace

std::string_view equipment_prototype(std::uint32_t equipment, bool hose_connected,
                                     const model::CompatRules* rules) {
    if (rules && equipment == model::kEquipJumppad) return rules->packed_jumppad;
    if (rules && (equipment & (model::kEquipDemoSign01 | model::kEquipDemoSign02 | model::kEquipDemoSign03))) {
        const auto signs = rules->lists.find("demonstration_signs");
        if (signs != rules->lists.end()) {
            const auto& paths = signs->second;
            if (paths.empty()) return {};
            const unsigned index = equipment == model::kEquipDemoSign01 ? 0u :
                                   equipment == model::kEquipDemoSign02 ? 1u : 2u;
            return paths[index % paths.size()];
        }
    }
    struct Entry {
        std::uint32_t bit;
        std::string_view prototype;
    };
    static constexpr Entry kTable[] = {
        {model::kEquipFireExtinguisher, "mod:Prototypes/Objects/Equipment/fireextinguisher.e4p"},
        {model::kEquipShears, "mod:Prototypes/Objects/Equipment/jawsoflife.e4p"},
        {model::kEquipChainsaw, "mod:Prototypes/Objects/Equipment/chainsaw.e4p"},
        {model::kEquipRoadblock, "mod:Prototypes/Objects/Equipment/roadblock.e4p"},
        {model::kEquipFlashGrenade, "mod:Prototypes/Objects/Equipment/flashgrenade.e4p"},
        {model::kEquipPistol, "mod:Prototypes/Objects/Equipment/gun.e4p"},
        {model::kEquipRifle, "mod:Prototypes/Objects/Equipment/rifle.e4p"},
        {model::kEquipFireAxe, "mod:Prototypes/Objects/Equipment/fireaxe.e4p"},
        {model::kEquipEmergencyCase, "mod:Prototypes/Objects/Equipment/emcase.e4p"},
        {model::kEquipStarterFlag, "mod:Prototypes/Objects/Equipment/starterflag.e4p"},
        {model::kEquipThwCase, "mod:Prototypes/Objects/Equipment/thwbag.e4p"},
        {model::kEquipMegaphone, "mod:Prototypes/Objects/Equipment/megaphone.e4p"},
        {model::kEquipJackhammer, "mod:Prototypes/Objects/Equipment/jackhammer.e4p"},
        {model::kEquipBottle, "mod:Prototypes/Objects/Equipment/bottle.e4p"},
        {model::kEquipLaptop, "mod:Prototypes/Objects/Equipment/scoutlaptop01.e4p"},
        {model::kEquipDealerCase, "mod:Prototypes/Objects/Equipment/dealerbag.e4p"},
        {model::kEquipDemoSign01, "mod:Prototypes/Objects/Equipment/demosign01.e4p"},
        {model::kEquipDemoSign02, "mod:Prototypes/Objects/Equipment/demosign02.e4p"},
        {model::kEquipDemoSign03, "mod:Prototypes/Objects/Equipment/demosign03.e4p"},
    };
    if (equipment & model::kEquipFireHose) {
        return hose_connected ? "mod:Prototypes/Objects/Equipment/firehose02.e4p"
                              : "mod:Prototypes/Objects/Equipment/firehose01.e4p";
    }
    for (const Entry& e : kTable) {
        if (equipment & e.bit) {
            return e.prototype;
        }
    }
    return {};
}

Mat4 hand_attachment_offset(std::string_view clip, std::uint32_t equipment) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    const auto is = [&](std::string_view name) {
        const auto same = [&](char a, char b) { return lower(a) == b; };
        return clip.size() == name.size() && std::equal(clip.begin(), clip.end(), name.begin(), same);
    };
    Mat4 r;
    // During the cut the right hand grips the rear handle; the bar follows the wrist down.
    if (equipment == model::kEquipChainsaw && is("usesaw")) {
        r.m[0] = {0, 0, -1, 0};
        r.m[2] = {1, 0, 0, -kChainsawRearGrip};
        return r;
    }
    // Hanging arm / hose / flag: hand_r +X points down and +Z points forward.
    // Rotate -90 deg about Y so prop +X -> hand +Z (forward) and prop +Z -> hand -X (up).
    if (is("idleequipped") || is("walkequipped") || is("runequipped") || is("usehose") || is("waveflag")) {
        r.m[0][0] = 0;
        r.m[0][2] = -1;
        r.m[2][0] = 1;
        r.m[2][2] = 0;
    }
    // Forward arm with rolled wrist: hand_r +X points forward, +Y up, +Z right.
    // Rotate -90 deg about X so prop +Y -> hand -Z (left) and prop +Z -> hand +Y (up).
    else if (is("useextinguis") || is("usesaw") || is("usescissors")) {
        r.m[1][1] = 0;
        r.m[1][2] = 1;
        r.m[2][1] = -1;
        r.m[2][2] = 0;
    }
    // The chainsaw bar extends toward local -X. Turn it around the grip, keeping Z up.
    if (equipment == model::kEquipChainsaw) {
        for (auto& row : r.m) {
            row[0] = -row[0];
            row[1] = -row[1];
        }
    }
    return r;
}

std::string_view ScriptedClip::update(std::string_view scripted, bool loops, double duration_ms, double dt_ms,
                                      std::uint8_t serial, bool active) {
    if (scripted != name_ || serial != serial_) {
        name_.assign(scripted);
        serial_ = serial;
        played_ms_ = 0;
        ended_ = false;
    } else {
        played_ms_ += std::max(0.0, dt_ms);
    }
    if (name_.empty() || duration_ms <= 0 || (!loops && ended_)) {
        return {}; // none, one the model lacks, or one the person moved on from
    }
    if (!loops && active) {
        ended_ = true; // walking off (or any work) ends a one-shot clip, also one still held
        return {};
    }
    return name_; // a one-shot clip past its end holds its last frame
}

// --- PersonAnimator --------------------------------------------------------------------

std::string_view PersonAnimator::pick(std::span<const std::string_view> names,
                                      const ClipSource& clips) const {
    for (const std::string_view n : names) {
        if (clips.clip_length(n) >= 0) {
            return n;
        }
    }
    return {};
}

void PersonAnimator::start(std::string_view name, int priority, bool upper, const ClipSource& clips) {
    const double length = clips.clip_length(name);
    if (length < 0) {
        return; // the model has no such clip
    }
    if (!shot_.name.empty() && shot_.priority > priority) {
        return; // something more important is playing
    }
    if (!upper) {
        // Fade in from what shows now: the one-shot that is cut short, or the base clip.
        if (!shot_.name.empty() && !shot_.upper) {
            fade_name_.assign(shot_.name);
            fade_ms_ = shot_.time_ms;
        } else {
            fade_name_ = body_;
            fade_ms_ = body_ms_;
        }
        fade_left_ = fade_name_.empty() ? 0 : kFadeMs;
    }
    shot_ = {name, 0, length, priority, upper};
}

PersonFrame PersonAnimator::update(const PersonPoseInput& input, PoseCounters counters, double dt_ms,
                                   const ClipSource& clips) {
    auto in = input;
    const double dt = std::max(0.0, dt_ms);
    fade_left_ = std::max(0.0, fade_left_ - dt);
    const bool override_pose = in.swimming || signalling(in.activity) || !in.action_clip.empty();
    if (override_pose) {
        in.aim = false;
        in.kneel = false;
    }
    const bool move = moving(in.speed) && !signalling(in.activity);
    const bool busy = !in.swimming && (move || in.activity != PersonActivity::None || in.carried ||
                                        in.carrying || in.injured || in.dead || in.led || in.leading);
    if (!in.action_clip.empty()) {
        scripted_.cover(in.anim_serial, busy);
    } else {
        const auto name = in.scripted;
        in.scripted = scripted_.update(name, name.empty() || clips.clip_loops(name),
                                       name.empty() ? 0 : clips.clip_length(name), dt, in.anim_serial, busy);
    }
    const bool down = (in.injured || in.dead) && !in.carried && !in.swimming;
    const bool kneeling = person_kneels(in);
    const bool rifle = has(in.equipment, model::kEquipRifle);
    if (!started_) {
        started_ = true;
        counters_ = counters;
        down_ = down;
        kneeling_ = kneeling;
    }

    // The one-shot clip that plays goes on, or ends with a fade back to the base clip.
    if (!shot_.name.empty()) {
        shot_.time_ms += dt * clips.clip_speed(shot_.name);
        const bool cut = shot_.priority < kPriorityFall &&
                         (override_pose || down || in.carried || in.led || (!shot_.upper && move));
        if (shot_.time_ms >= shot_.length_ms || cut) {
            if (!shot_.upper) {
                fade_name_.assign(shot_.name);
                fade_ms_ = std::min(shot_.time_ms, shot_.length_ms);
                fade_left_ = kFadeMs;
            }
            shot_ = {};
        }
    }
    // What happened since the last frame.
    if (down && !down_) {
        start(in.variant % 2 == 0 ? "becomeunconsc" : "becomeunconsc2", kPriorityFall, false, clips);
    }
    if (!down && shot_.priority == kPriorityFall) shot_ = {}; // healed or carried away
    if (!down && !override_pose && !in.carried && !in.led) {
        if (rifle && !move && kneeling != kneeling_) {
            start(kneeling ? "kneelrifle" : "standrifle", kPriorityKneel, false, clips);
        }
        if (counters.throws != counters_.throws) {
            start("throwgrenade02", kPriorityThrow, false, clips);
        }
        if (counters.shots != counters_.shots) {
            // A light gun's shot is the upper body only: shootrifle kneels.
            start(rifle ? "shootrifle" : "pistolshoot", kPriorityShot, move || (rifle && in.light_gun), clips);
        }
        if (counters.hits != counters_.hits && in.activity != PersonActivity::FistFight) {
            start("becomeshot", kPriorityHit, move, clips);
        }
    }

    // The base clip.
    std::array<std::string_view, kPersonClipChoices> names;
    const std::string_view base = pick(person_clips(in, names), clips);
    const bool restart = in.anim_serial != anim_serial_ &&
                         ((!in.scripted.empty() && base == in.scripted) ||
                          (!in.action_clip.empty() && base == in.action_clip));
    anim_serial_ = in.anim_serial;
    if (base != body_ || restart) {
        if (!body_.empty() && (shot_.name.empty() || shot_.upper)) {
            fade_name_ = body_;
            fade_ms_ = body_ms_;
            fade_left_ = kFadeMs;
        }
        // Carry elapsed clip time across gait changes, even when the new cycle is shorter.
        const double cycle = !restart && gait(body_) && gait(base) ? clips.clip_length(base) : 0;
        body_ms_ = cycle > 0 ? std::fmod(body_ms_, cycle) : 0;
        body_.assign(base);
    } else if (!body_.empty()) {
        double rate = clips.clip_speed(body_);
        const double length = clips.clip_length(body_);
        if (in.activity == PersonActivity::Throw && body_ == "throwgrenade01" && length > 0) {
            rate = length / kThrowWindupMs; // the release comes when the thing lands
        }
        body_ms_ += dt * rate;
        if (length > 0) {
            // A timed tool action keeps swinging. A script playing the same swing once still holds.
            // A mod's own action keeps its clip going whether or not the clip is a looping one.
            const bool repeat = (in.activity == PersonActivity::UseEquipment && body_ == "useaxe") ||
                                (in.loop_action && body_ == in.action_clip);
            body_ms_ = (repeat || clips.clip_loops(body_)) ? std::fmod(body_ms_, length)
                                                          : std::min(body_ms_, length);
        }
    }
    // A blow: the fight clip goes to its next strike, so the fist lands with the hit.
    if (counters.blows != counters_.blows) {
        const auto strikes = fist_strikes_ms(body_);
        if (!strikes.empty()) {
            constexpr double kLead = 60; // the fist is almost there when the hit counts
            double next = strikes.front();
            for (const double s : strikes) {
                if (s - kLead >= body_ms_ - 150) {
                    next = s;
                    break;
                }
            }
            const double to = std::max(0.0, next - kLead);
            if (std::abs(to - body_ms_) > 30) {
                if (shot_.name.empty() || shot_.upper) {
                    fade_name_ = body_;
                    fade_ms_ = body_ms_;
                    fade_left_ = kFadeMs * 0.6;
                }
                body_ms_ = to;
            }
        }
    }
    counters_ = counters;
    down_ = down;
    kneeling_ = kneeling;

    // The upper body over moving legs.
    const std::string_view upper = shot_.upper ? std::string_view{} : person_upper_clip(in);
    if (upper != upper_) {
        upper_.assign(upper);
        upper_ms_ = 0;
    } else if (!upper_.empty()) {
        upper_ms_ += dt * clips.clip_speed(upper_);
        const double length = clips.clip_length(upper_);
        if (length > 0) {
            upper_ms_ = clips.clip_loops(upper_) ? std::fmod(upper_ms_, length) : std::min(upper_ms_, length);
        }
    }

    PersonFrame f;
    if (!shot_.name.empty() && !shot_.upper) {
        f.body = {shot_.name, shot_.time_ms};
    } else {
        f.body = {body_, body_ms_};
    }
    if (fade_left_ > 0 && !fade_name_.empty()) {
        f.fade_from = {fade_name_, fade_ms_};
        f.fade = static_cast<float>(1.0 - fade_left_ / kFadeMs);
    }
    if (!shot_.name.empty() && shot_.upper) {
        f.upper = {shot_.name, shot_.time_ms};
    } else if (!upper_.empty()) {
        f.upper = {upper_, upper_ms_};
    }
    f.aim_upper = in.aim && !down && !in.led;
    return f;
}

} // namespace oe::render
