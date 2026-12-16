#include "order_log.hpp"

#include <algorithm>
#include <cstdio>

namespace oe::viewer {
namespace {

std::string describe(const sim::Simulation& sim, sim::ObjectId id) {
    const sim::World& w = sim.world();
    const std::uint32_t s = w.slot(id);
    if (!id || s == sim::World::kNoSlot) {
        return "ground";
    }
    const std::string& proto = w.prototype(s);
    const std::string file = proto.substr(proto.find_last_of('/') + 1);
    return "'" + w.name(s) + "' #" + std::to_string(id.value) + " " + file +
           ((w.flags(s) & sim::kHidden) ? " (hidden)" : "") + (sim.fire().is_burning(id) ? " (burning)" : "");
}

bool has(const sim::World& w, sim::ObjectId id, std::string_view command) {
    const std::uint32_t s = w.slot(id);
    return s != sim::World::kNoSlot && w.find_command(s, command) != nullptr;
}

void print(double time, const std::string& text) {
    std::fprintf(stderr, "[log %7.1f] %s\n", time, text.c_str());
}

} // namespace

void OrderLog::order(const sim::Simulation& sim, std::string_view command, bool picked, sim::ObjectId unit,
                     sim::ObjectId target, Vec3 position, std::string_view refused) {
    std::string text = "order ";
    text += command.empty() ? std::string_view("(none takes this click)") : command;
    text += picked ? " (picked)" : " (default click)";
    text += " by " + describe(sim, unit) + " on " + describe(sim, target) + " at " +
            std::to_string(static_cast<int>(position.x)) + " " + std::to_string(static_cast<int>(position.y));
    if (!refused.empty()) {
        text += " REFUSED: ";
        text += refused;
    }
    print(sim.time(), text);
}

void OrderLog::state(const sim::Simulation& sim, std::span<const sim::ObjectId> selected,
                     std::span<const script::CommandButton> buttons) {
    const sim::World& w = sim.world();

    std::string selection;
    for (const sim::ObjectId id : selected.first(std::min<std::size_t>(selected.size(), 4))) {
        const std::uint32_t s = w.slot(id);
        if (s == sim::World::kNoSlot) {
            continue;
        }
        selection += "\n  " + describe(sim, id) + " equipment " + std::to_string(sim.equipment(id)) + "; has";
        for (const sim::ObjectCommand& c : w.commands(s)) {
            selection += " " + c.name + (c.enabled ? "" : "(off)");
        }
    }
    if (!selection.empty()) {
        selection += "\n  buttons:";
        for (const script::CommandButton& b : buttons) {
            selection += " " + b.name + (b.enabled ? "" : "(off)");
        }
    }
    if (selection != selection_) {
        selection_ = selection;
        print(sim.time(), selection.empty() ? "nothing selected" : "selected:" + selection);
    }

    std::string hoses;
    for (const sim::Hose& h : sim.hoses()) {
        hoses += "\n  held by " + describe(sim, h.holder) + " from " + describe(sim, h.source) + " marks:";
        for (const char* mark : {"ALARM_DUMMY", "MoveTo", "ZZ_pumpon", "DummyPumpEnabled", "ZZ_empty", "has_wv"}) {
            if (has(w, h.source, mark)) {
                hoses += " ";
                hoses += mark;
            }
        }
        const std::uint32_t s = w.slot(h.holder);
        const sim::ObjectCommand* ext = s == sim::World::kNoSlot ? nullptr : w.find_command(s, "Extinguish");
        hoses += !ext           ? "; holder has no Extinguish"
                 : ext->enabled ? "; Extinguish on"
                                : "; Extinguish off";
    }
    if (hoses != hoses_) {
        hoses_ = hoses;
        print(sim.time(), hoses.empty() ? "no hose connected" : "hoses:" + hoses);
    }
}

} // namespace oe::viewer
