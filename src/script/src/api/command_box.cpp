// The one place that turns a boxed command into a sim::Command (see bridge.hpp): a table with
// one small function per alternative, and the hook that queues a second ACTION_NEWLIST.
#include "api/bridge.hpp"

#include "oe/script/script_report.hpp"

#include <algorithm>
#include <memory>
#include <utility>

namespace oe::legacy_api::bridge {

namespace {

// The units the running PushActions has given a new action list; null outside one.
// Simulation thread only, like the scripts.
std::vector<std::uint32_t>* listed = nullptr;

// A second ACTION_NEWLIST for a unit within one call queues after the first instead of
// dropping what the call just gave it.
void queue_after_own_list(sim::ObjectId unit, sim::ActionInsert& insert) {
    if (!listed || insert != sim::ActionInsert::NewList) {
        return;
    }
    if (std::find(listed->begin(), listed->end(), unit.value) == listed->end()) {
        listed->push_back(unit.value);
    } else {
        insert = sim::ActionInsert::Append;
    }
}

template <class C> void queue_after_own_list(C& c) {
    if constexpr (requires { c.insert; c.object; }) {
        queue_after_own_list(c.object, c.insert);
    } else if constexpr (requires { c.insert; c.person; }) {
        queue_after_own_list(c.person, c.insert);
    }
}

template <class... Ts>
void execute_alternative(const sim::detail::TypeList<Ts...>*, std::size_t index, void* owned) {
    using Fn = void (*)(void*);
    static constexpr Fn table[] = {+[](void* p) {
        std::unique_ptr<Ts> box(static_cast<Ts*>(p));
        queue_after_own_list(*box);
        if (sim::Simulation* s = simulation()) {
            const sim::CommandMessage message{sim::kSystemPlayer, sim::Command(std::move(*box))};
            (void)s->take_rejection();
            s->execute(message);
            if (const std::string why = s->take_rejection(); !why.empty() && script::reporting()) {
                script::report_rejected(sim::describe(message.command) + ": " + why);
            }
        }
    }...};
    table[index](owned);
}

} // namespace

CallLists::CallLists(bool queue) : outer_(std::exchange(listed, queue ? &units_ : nullptr)) {}

CallLists::~CallLists() {
    listed = outer_;
}

void execute_boxed(std::size_t index, void* owned) {
    execute_alternative(static_cast<const sim::CommandTypes*>(nullptr), index, owned);
}

} // namespace oe::legacy_api::bridge
