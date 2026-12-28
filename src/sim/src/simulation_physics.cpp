// Physics commands: a script's switches and forces reach the bodies through the command queue
// (docs/sim.md, "Physics"), so that replays and the server see them.
#include "oe/sim/simulation.hpp"

#include <type_traits>

namespace oe::sim {

bool Simulation::apply_physics(const CommandMessage& msg) {
    using PhysicsCommands = CommandSet<cmd::SetPhysics, cmd::ApplyForce, cmd::ExplosionForce>;
    return PhysicsCommands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!PhysicsCommands::contains<T>) {
                return false;
            } else {
                // Physics is the game's own business (scripts), not a player's order.
                if (msg.issuer != kSystemPlayer) {
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint16_t>(msg.command.index()), "physics is for scripts"});
                    return true;
                }
                bool ok = false;
                if constexpr (std::is_same_v<T, cmd::SetPhysics>) {
                    ok = physics_.set(world_, terrain_, c.object, c.what, c.value, c.vec);
                } else if constexpr (std::is_same_v<T, cmd::ApplyForce>) {
                    ok = physics_.apply_force(world_, c.object, c.force, c.point, c.impulse);
                } else {
                    physics_.explode(world_, c.object, c.radius, c.speed);
                    ok = true;
                }
                if (!ok) {
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint16_t>(msg.command.index()), "no such object or body"});
                }
                return true;
            }
        },
        msg.command, false);
}

} // namespace oe::sim
