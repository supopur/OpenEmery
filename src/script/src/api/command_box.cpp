// The one place that turns a boxed command into a sim::Command (see bridge.hpp): a table with
// one small function per alternative.
#include "api/bridge.hpp"

#include "oe/script/script_report.hpp"

#include <memory>
#include <utility>

namespace oe::legacy_api::bridge {

namespace {

bool accepted = false; // of the last command

template <class... Ts>
void execute_alternative(const sim::detail::TypeList<Ts...>*, std::size_t index, void* owned) {
    using Fn = void (*)(void*);
    static constexpr Fn table[] = {+[](void* p) {
        std::unique_ptr<Ts> box(static_cast<Ts*>(p));
        accepted = false;
        if (sim::Simulation* s = simulation()) {
            const sim::CommandMessage message{sim::kSystemPlayer, sim::Command(std::move(*box))};
            (void)s->take_rejection();
            s->execute(message);
            const std::string why = s->take_rejection();
            accepted = why.empty();
            if (!why.empty() && script::reporting()) {
                script::report_rejected(sim::describe(message.command) + ": " + why);
            }
        }
    }...};
    table[index](owned);
}

} // namespace

void execute_boxed(std::size_t index, void* owned) {
    execute_alternative(static_cast<const sim::CommandTypes*>(nullptr), index, owned);
}

bool last_accepted() {
    return accepted;
}

} // namespace oe::legacy_api::bridge
