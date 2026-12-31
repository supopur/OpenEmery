// The one place that turns a stack-allocated command into a sim::Command (see bridge.hpp):
// a table with one small function per alternative.
#include "api/bridge.hpp"

#include "oe/script/script_report.hpp"

#include <type_traits>
#include <utility>

namespace oe::legacy_api::bridge {

namespace {

bool accepted = false; // of the last command

// What a hook's script may still do (D-184): none of these touches anything the engine can be
// walking when it asks. Everything else is refused.
template <class C>
constexpr bool kAllowedInHook =
    std::is_same_v<C, sim::cmd::SetData> || std::is_same_v<C, sim::cmd::AddData> ||
    std::is_same_v<C, sim::cmd::RemoveData> || std::is_same_v<C, sim::cmd::SetDataPrivate> ||
    std::is_same_v<C, sim::cmd::SetProfileData> || std::is_same_v<C, sim::cmd::RemoveProfileData> ||
    std::is_same_v<C, sim::cmd::RaiseEvent> || std::is_same_v<C, sim::cmd::StartTimer> ||
    std::is_same_v<C, sim::cmd::CancelTimer> || std::is_same_v<C, sim::cmd::CancelObjectTimers> ||
    std::is_same_v<C, sim::cmd::SetTimerPaused>;

template <class... Ts>
void execute_alternative(const sim::detail::TypeList<Ts...>*, std::size_t index, void* stack_cmd) {
    using Fn = void (*)(void*);
    static constexpr Fn table[] = {+[](void* p) {
        accepted = false;
        if (sim::Simulation* s = simulation()) {
            if (s->in_hook() && !kAllowedInHook<Ts>) {
                if (script::reporting()) {
                    const sim::Command command(std::move(*static_cast<Ts*>(p)));
                    script::report_rejected("OEHook: commands are refused inside a hook: " +
                                            sim::describe(command));
                }
                return;
            }
            const sim::CommandMessage message{sim::kSystemPlayer, sim::Command(std::move(*static_cast<Ts*>(p)))};
            (void)s->take_rejection();
            s->execute(message);
            const std::string why = s->take_rejection();
            accepted = why.empty();
            if (!why.empty() && script::reporting()) {
                script::report_rejected(sim::describe(message.command) + ": " + why);
            }
        }
    }...};
    table[index](stack_cmd);
}

} // namespace

void execute_boxed(std::size_t index, void* stack_cmd) {
    execute_alternative(static_cast<const sim::CommandTypes*>(nullptr), index, stack_cmd);
}

bool last_accepted() {
    return accepted;
}

} // namespace oe::legacy_api::bridge
