// cmd::SetLook: the light and colour settings scripts hold (docs/modding/look.md "Scripts"). The
// simulation only keeps them; every client blends them over its own look files.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

bool Simulation::apply_look(const CommandMessage& msg) {
    const auto* c = msg.command.get_if<cmd::SetLook>();
    if (!c) {
        return false;
    }
    const auto reject = [&](const char* why) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()), why});
    };
    if (msg.issuer != kSystemPlayer) { // the game and its scripts only, never a client
        reject("only the game may do this");
        return true;
    }
    if (!std::isfinite(c->x) || !std::isfinite(c->y) || !std::isfinite(c->z) || !std::isfinite(c->seconds)) {
        reject("the look values are not numbers");
        return true;
    }
    const double now = time();
    const float seconds = std::clamp(c->seconds, 0.0f, 3600.0f);
    std::erase_if(look_overrides_, [now](const model::LookOverride& o) { return o.gone(now); });
    // From where a setting is now towards where it is wanted.
    const auto turn = [&](model::LookOverride& o, const model::LookValue& to, float weight) {
        o.from = o.value_at(now);
        o.weight_from = o.weight_at(now);
        o.to = to;
        o.weight_to = weight;
        o.start = now;
        o.seconds = seconds;
    };
    if (c->clear && c->setting.empty()) {
        for (model::LookOverride& o : look_overrides_) {
            turn(o, o.value_at(now), 0);
        }
    } else {
        const auto param = model::find_look_param(c->setting);
        if (!param) {
            reject("there is no such look setting");
            return true;
        }
        const auto index = static_cast<std::uint16_t>(*param);
        auto at = std::lower_bound(look_overrides_.begin(), look_overrides_.end(), index,
                                   [](const model::LookOverride& o, std::uint16_t p) { return o.param < p; });
        const bool held = at != look_overrides_.end() && at->param == index;
        if (c->clear) {
            if (held) turn(*at, at->value_at(now), 0);
        } else {
            const model::LookParamInfo& info = model::kLookParamInfo[index];
            model::LookValue value{c->x, info.components == 3 ? c->y : c->x, info.components == 3 ? c->z : c->x};
            for (float& v : value) {
                v = std::clamp(v, info.minimum, info.maximum);
            }
            if (!held) {
                // A new one comes in by its weight: the value itself stands.
                at = look_overrides_.insert(at, model::LookOverride{index, value, value, 0, 0, now, 0});
            }
            turn(*at, value, 1);
        }
    }
    // What was let go at once is gone.
    std::erase_if(look_overrides_, [now](const model::LookOverride& o) { return o.gone(now); });
    return true;
}

} // namespace oe::sim
