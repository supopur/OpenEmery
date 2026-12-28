// OpenEmery OEFire namespace script API implementation (api/openemery/fire.json).
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>

namespace oe::legacy_api::OEFire {

bool SetFireParam(const char* name, float value) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !name || !std::isfinite(value) || !s->fire().params().get(name).has_value()) {
        return false;
    }
    bridge::execute(sim::cmd::SetFireParam{name, value});
    return true;
}

float GetFireParam(const char* name) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !name) {
        return 0.0f;
    }
    return s->fire().params().get(name).value_or(0.0f);
}

float GetHeatRelease(Actor* target) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(target)) {
        return 0.0f;
    }
    if (const sim::ObjectId oid = bridge::as_object(*target)) {
        return s->fire().heat_release(oid);
    }
    if (const sim::FireId fid = bridge::as_fire(*target)) {
        const auto info = s->fire().fire(fid);
        return info ? info->heat_release : 0.0f;
    }
    return 0.0f;
}

float GetIgnitionDose(Actor* target) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(target)) {
        return 0.0f;
    }
    if (const sim::ObjectId oid = bridge::as_object(*target)) {
        return s->fire().ignition_dose(oid);
    }
    if (const sim::FireId fid = bridge::as_fire(*target)) {
        const auto info = s->fire().fire(fid);
        if (!info || info->ignition_energy <= 0.0f) {
            return 0.0f;
        }
        return std::clamp(info->ignition_dose / info->ignition_energy, 0.0f, 1.0f);
    }
    return 0.0f;
}

void PushActionExtinguishWith(GameObject* caller, ActionInsertMode mode, Actor* target, OEFire::Agent agent,
                              float flow) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(caller) || !bridge::valid_ptr(target)) {
        return;
    }
    const sim::ObjectId caller_id = bridge::as_object(*caller);
    const sim::ObjectId target_obj = bridge::as_object(*target);
    const sim::FireId target_fire = bridge::as_fire(*target);
    if (!caller_id || (!target_obj && !target_fire)) {
        return;
    }
    const auto ai = static_cast<long>(agent);
    if (ai < 0 || ai >= static_cast<long>(sim::kAgentCount)) {
        return;
    }
    const bool is_vehicle = bridge::is_kind(*caller, sim::ObjectKind::Vehicle);
    const auto& fp = s->fire().params();
    sim::cmd::ExtinguishAction cmd;
    cmd.object = caller_id;
    cmd.target = target_obj;
    cmd.fire = target_fire;
    if (target_fire) {
        if (const auto info = s->fire().fire(target_fire)) {
            cmd.target = info->object;
            cmd.point = info->position;
        }
    } else {
        cmd.point = bridge::vec_from_legacy(target->GetPosition());
    }
    cmd.agent = static_cast<sim::Agent>(ai);
    cmd.mode = is_vehicle ? sim::ExtinguishMode::Cannon : sim::ExtinguishMode::Hand;
    cmd.rate = flow > 0.0f ? flow
                           : (is_vehicle ? fp.legacy_cannon_flow : 20.0f * fp.legacy_flow_per_energy);
    cmd.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(cmd));
}

void CutPower(Actor* target) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(target)) {
        return;
    }
    if (const sim::FireId fid = bridge::as_fire(*target)) {
        if (const auto info = s->fire().fire(fid)) {
            bridge::execute(sim::cmd::SetFireValue{info->object, fid, sim::FireValue::Live, 0.0f});
        }
        return;
    }
    if (const sim::ObjectId oid = bridge::as_object(*target)) {
        auto check_and_cut = [&](sim::FireId fid) {
            if (const auto info = s->fire().fire(fid);
                info && info->fire_class == sim::FireClass::Electrical) {
                bridge::execute(sim::cmd::SetFireValue{oid, fid, sim::FireValue::Live, 0.0f});
            }
        };
        if (const sim::FireId own = s->fire().own_fire(oid)) {
            check_and_cut(own);
        }
        const std::size_t n = s->fire().num_fire_children(oid);
        for (std::size_t i = 0; i < n; ++i) {
            check_and_cut(s->fire().fire_child(oid, i));
        }
    }
}

void CloseGasValve(Actor* target) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(target)) {
        return;
    }
    if (const sim::FireId fid = bridge::as_fire(*target)) {
        if (const auto info = s->fire().fire(fid)) {
            bridge::execute(sim::cmd::SetFireValue{info->object, fid, sim::FireValue::Live, 0.0f});
        }
        return;
    }
    if (const sim::ObjectId oid = bridge::as_object(*target)) {
        auto check_and_close = [&](sim::FireId fid) {
            if (const auto info = s->fire().fire(fid); info && info->fire_class == sim::FireClass::Gas) {
                bridge::execute(sim::cmd::SetFireValue{oid, fid, sim::FireValue::Live, 0.0f});
            }
        };
        if (const sim::FireId own = s->fire().own_fire(oid)) {
            check_and_close(own);
        }
        const std::size_t n = s->fire().num_fire_children(oid);
        for (std::size_t i = 0; i < n; ++i) {
            check_and_close(s->fire().fire_child(oid, i));
        }
    }
}

void SetFireClass(Actor* target, OEFire::FireClass fire_class) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(target)) {
        return;
    }
    const auto ci = static_cast<long>(fire_class);
    const float value = ci < 0 ? -1.0f : static_cast<float>(ci);
    if (const sim::FireId fid = bridge::as_fire(*target)) {
        if (const auto info = s->fire().fire(fid)) {
            bridge::execute(sim::cmd::SetFireValue{info->object, fid, sim::FireValue::Class, value});
        }
        return;
    }
    if (const sim::ObjectId oid = bridge::as_object(*target)) {
        bridge::execute(sim::cmd::SetFireValue{oid, {}, sim::FireValue::Class, value});
    }
}

OEFire::FireClass GetFireClass(Actor* target) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(target)) {
        return OEFire::FIRECLASS_SOLID;
    }
    if (const sim::FireId fid = bridge::as_fire(*target)) {
        if (const auto info = s->fire().fire(fid)) {
            return static_cast<OEFire::FireClass>(info->fire_class);
        }
        return OEFire::FIRECLASS_SOLID;
    }
    if (const sim::ObjectId oid = bridge::as_object(*target)) {
        return static_cast<OEFire::FireClass>(s->fire().fire_class(oid));
    }
    return OEFire::FIRECLASS_SOLID;
}

bool IsLive(Actor* target) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(target)) {
        return false;
    }
    if (const sim::FireId fid = bridge::as_fire(*target)) {
        const auto info = s->fire().fire(fid);
        return info && info->live;
    }
    const sim::ObjectId oid = bridge::as_object(*target);
    return oid && s->fire().is_live(oid);
}

} // namespace oe::legacy_api::OEFire
