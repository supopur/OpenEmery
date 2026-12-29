#pragma once

#include "oe/sim/simulation.hpp"

namespace oe::sim {

// One command, including when a script runs another command inside it.
struct Simulation::CommandChecks {
    Simulation& sim;
    const CommandMessage& msg;

    void reject(std::string why) const {
        sim.rejection_ = why;
        sim.events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                      std::move(why)});
    }

    bool check(ObjectId id) const {
        std::string reason;
        if (sim.allowed(msg.issuer, id, reason)) return true;
        reject(std::move(reason));
        return false;
    }

    bool check_mover(ObjectId id) const {
        if (!check(id)) return false;
        if (sim.world_.mover(id)) return true;
        reject("the object cannot act");
        return false;
    }

    bool system_only() const {
        if (msg.issuer == kSystemPlayer) return true;
        reject("only the game may do this");
        return false;
    }
};

inline Action make_action(Action::Type type) {
    Action a;
    a.type = type;
    return a;
}

} // namespace oe::sim
