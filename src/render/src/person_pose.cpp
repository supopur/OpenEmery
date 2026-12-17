#include "oe/render/person_pose.hpp"

#include "oe/model/unit.hpp"

#include <algorithm>

namespace oe::render {

std::span<const std::string_view> person_clips(const PersonPoseInput& in, std::span<std::string_view, 4> out) {
    std::size_t n = 0;
    auto add = [&](std::string_view name) {
        if (n < out.size() && !name.empty()) {
            out[n++] = name;
        }
    };
    const bool moving = in.speed > 1 || in.speed < -1;
    const bool run = in.speed > kPersonRunSpeed;
    const bool equipped = in.equipment != model::kEquipNone;
    if (in.dead) {
        add("unconscious01");
    } else if (in.carried) {
        add(moving ? "walkinjured02" : "idleinjured02");
    } else if (in.injured) {
        add("layingwounded01");
        add("unconscious01");
    } else if (in.carrying) {
        add(moving ? "walkinjured" : "idleinjured");
    } else if (moving) {
        if (equipped) {
            add(run ? "runequipped" : "walkequipped");
        }
        add(run ? "run" : "walk");
        add("walk");
    } else {
        switch (in.activity) {
        case PersonActivity::Extinguish:
        case PersonActivity::Cool:
            if (in.equipment & model::kEquipFireHose) {
                add("usehose");
            } else if (in.equipment & model::kEquipFireExtinguisher) {
                add("useextinguis");
            }
            break;
        case PersonActivity::UseEquipment:
            if (in.equipment & model::kEquipFireAxe) {
                add("useaxe");
            } else if (in.equipment & model::kEquipChainsaw) {
                add("usesaw");
            } else if (in.equipment & model::kEquipShears) {
                add("usescissors");
            }
            break;
        case PersonActivity::Heal:
            add("treatinjured1");
            break;
        case PersonActivity::Lift:
            add("getinjuredup");
            break;
        case PersonActivity::EnterVehicle:
            add("carenter");
            break;
        case PersonActivity::None:
            add(in.scripted);
            break;
        }
        if (equipped) {
            add("idleequipped");
        }
        add("idle");
    }
    return out.first(n);
}

std::string_view equipment_prototype(std::uint32_t equipment, bool hose_connected) {
    struct Entry {
        std::uint32_t bit;
        std::string_view prototype;
    };
    static constexpr Entry kTable[] = {
        {model::kEquipFireExtinguisher, "mod:Prototypes/Objects/Equipment/fireextinguisher.e4p"},
        {model::kEquipShears, "mod:Prototypes/Objects/Equipment/jawsoflife.e4p"},
        {model::kEquipChainsaw, "mod:Prototypes/Objects/Equipment/chainsaw.e4p"},
        {model::kEquipJumppad, "mod:Prototypes/Objects/Equipment/jumppad01.e4p"},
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

std::string_view ScriptedClip::update(std::string_view scripted, bool loops, double duration_ms, double dt_ms) {
    if (scripted != name_) {
        name_.assign(scripted);
        played_ms_ = 0;
        return name_;
    }
    if (name_.empty()) {
        return {};
    }
    played_ms_ += std::max(0.0, dt_ms);
    if (!loops && duration_ms > 0 && played_ms_ >= duration_ms) {
        return {}; // played once: the person's own clips again
    }
    return name_;
}

float person_clip_rate(std::string_view clip, float speed) {
    const float s = speed < 0 ? -speed : speed;
    if (clip.starts_with("walk")) {
        return std::clamp(s / 110.0f, 0.4f, 2.5f);
    }
    if (clip.starts_with("run")) {
        return std::clamp(s / 300.0f, 0.5f, 2.5f);
    }
    return 1;
}

} // namespace oe::render
