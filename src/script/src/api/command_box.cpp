// The one place that turns a boxed command into the sim::Command variant (see bridge.hpp).
// Kept in its own file: instantiating the variant for ~110 alternatives is slow to compile and
// large in Debug, and no other translation unit may do it.
#include "api/bridge.hpp"

#include <memory>

namespace oe::legacy_api::bridge {

namespace {

template <class... Ts>
void execute_alternative(const std::variant<Ts...>*, std::size_t index, void* owned) {
    using Fn = void (*)(void*);
    static constexpr Fn table[] = {+[](void* p) {
        std::unique_ptr<Ts> box(static_cast<Ts*>(p));
        if (sim::Simulation* s = simulation()) {
            s->execute(sim::CommandMessage{sim::kSystemPlayer, sim::Command(std::move(*box))});
        }
    }...};
    table[index](owned);
}

} // namespace

void execute_boxed(std::size_t index, void* owned) {
    execute_alternative(static_cast<const sim::Command*>(nullptr), index, owned);
}

} // namespace oe::legacy_api::bridge
