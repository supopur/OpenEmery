#include "oe/sim/simulation.hpp"
#include "command_checks.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace oe::sim {

bool Simulation::apply_fire_orders(const CommandMessage& msg) {
    using Commands = CommandSet<
        cmd::AerialOrder, cmd::WaterOrder, cmd::Ignite, cmd::StopBurning, cmd::ExtinguishAll,
        cmd::Extinguish, cmd::Explode, cmd::ExplodeAt, cmd::SetFireValue, cmd::SetWind, cmd::SetFireParam,
        cmd::SetRule, cmd::ExtinguishAction, cmd::SetFireMaterial>;
    const CommandChecks checks{*this, msg};
    return Commands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, cmd::AerialOrder>) {
                if (checks.system_only() && !aerial_order(c)) rejection_ = "aerial order refused";
            } else if constexpr (std::is_same_v<T, cmd::WaterOrder>) {
                if (!checks.system_only()) return true;
                std::string reason;
                if ((c.operation == WaterOperation::Feed || c.operation == WaterOperation::Stream) &&
                    (!may_command(c.player, c.vehicle, &reason) || !may_command(c.player, c.person, &reason))) {
                    rejection_ = "water connection: " + reason;
                    events_.push_back(event::CommandRejected{c.player, static_cast<std::uint16_t>(msg.command.index()),
                                                             rejection_});
                    return true;
                }
                if (!water_order(c)) rejection_ = "water order refused";
            } else if constexpr (std::is_same_v<T, cmd::Ignite>) {
                if (checks.system_only()) {
                    fire_.ignite(world_, c.object, c.fire, c.heat, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::StopBurning>) {
                if (checks.system_only()) {
                    fire_.stop_burning(c.object, c.fire, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::ExtinguishAll>) {
                if (checks.system_only()) {
                    fire_.extinguish_all(fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::Extinguish>) {
                if (checks.system_only()) {
                    const std::uint32_t bs = c.by ? world_.slot(c.by) : World::kNoSlot;
                    const Vec3 by_pos = bs != World::kNoSlot ? world_.position(bs) : Vec3{};
                    fire_.extinguish(c.object, c.fire, c.agent, c.amount,
                                     bs != World::kNoSlot ? &by_pos : nullptr, c.by, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::Explode>) {
                if (checks.system_only() && checks.check(c.object)) {
                    fire_.explode(world_, c.object, c.force, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::ExplodeAt>) {
                if (checks.system_only()) {
                    fire_.explode_at(c.position, c.force > 0 ? c.force : fire_.params().explosion_default_force,
                                     c.radius, kNoObject, fire_events_);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetFireValue>) {
                if (checks.system_only() && !fire_.set_value(world_, c.object, c.fire, c.what, c.value, fire_events_)) {
                    checks.reject("no such fire or value");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetFireMaterial>) {
                if (checks.system_only() && !fire_.set_material(c.object, c.fire, c.name)) {
                    checks.reject("no such fire or material");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetWind>) {
                if (checks.system_only()) {
                    // The weather's wind is the fire's: one wind, set at once.
                    const float len = std::sqrt(c.direction.x * c.direction.x + c.direction.y * c.direction.y);
                    const float speed = std::isfinite(c.speed) ? std::max(0.0f, c.speed) : 0.0f;
                    if (len > 1e-6f && std::isfinite(len)) {
                        weather_.set_wind_now(c.direction.x / len * speed, c.direction.y / len * speed);
                    } else {
                        weather_.set_wind_now(speed, 0.0f);
                    }
                    sync_wind();
                }
            } else if constexpr (std::is_same_v<T, cmd::SetFireParam>) {
                if (checks.system_only() && !fire_.set_param(c.name, c.value)) {
                    checks.reject("no fire parameter named '" + c.name + "'");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetRule>) {
                if (checks.system_only() && !set_rule(c.name, c.value)) {
                    checks.reject("no rule named '" + c.name + "' or a bad value");
                }
            } else if constexpr (std::is_same_v<T, cmd::ExtinguishAction>) {
                if (checks.check_mover(c.object)) {
                    Action a = make_action(c.cool_target ? Action::Type::Cool : Action::Type::Extinguish);
                    a.other = c.target;
                    a.fire = c.fire;
                    a.target = c.point;
                    a.value = std::max(0.0f, c.rate);
                    a.agent = static_cast<std::uint8_t>(c.agent);
                    a.mode = static_cast<std::uint8_t>(c.mode);
                    a.plain_order = c.plain_order;
                    push_action(c.object, a, c.insert);
                }
            }
            return true;
        },
        msg.command, false);
}

} // namespace oe::sim
