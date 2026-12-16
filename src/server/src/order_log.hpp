// --log-orders: what a play session needs to explain a missing or refused order. Prints
// orders and their outcome, the selected units' buttons and every connected hose with the
// water marks on its source, each only when it changes. All on the simulation thread.
#pragma once

#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/sim/simulation.hpp"

#include <span>
#include <string>
#include <string_view>

namespace oe::server {

class OrderLog {
  public:
    // One order given to one unit; `refused` is empty when it ran. An empty command: no
    // order of the unit took this click.
    void order(const sim::Simulation& sim, std::string_view command, bool picked, sim::ObjectId unit,
               sim::ObjectId target, Vec3 position, std::string_view refused);
    // The selection's buttons and the hoses, when either differs from the last call.
    void state(const sim::Simulation& sim, std::span<const sim::ObjectId> selected,
               std::span<const script::CommandButton> buttons);

  private:
    std::string selection_, hoses_;
};

} // namespace oe::server
