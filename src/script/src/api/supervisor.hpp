#pragma once
// Internal: asks the players' supervisor windows to play a clip (sim::MessageKind::Supervisor,
// docs/presentation.md "In-game interface"). The name goes as the script gave it, a key or a file: each
// view finds the clip in its own files. Used by Mission::PlayComment, Mission::AddObjectivePlayComment
// and OEUI::ShowSupervisor.

#include "api/bridge.hpp"

#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

namespace oe::legacy_api {

inline constexpr std::size_t kMaxSupervisorName = 1024;
inline constexpr float kMaxSupervisorSeconds = 600;

// `seconds`: how long a picture stays; negative or not finite: the view's default.
inline void play_supervisor(const char* name, float seconds = -1) {
    if (!bridge::simulation() || !name || !*name) {
        return;
    }
    const std::string_view n(name);
    if (n.size() > kMaxSupervisorName) {
        return;
    }
    const float s = std::isfinite(seconds) && seconds >= 0 ? std::fmin(seconds, kMaxSupervisorSeconds) : -1.0f;
    bridge::execute(sim::cmd::ShowMessage{sim::MessageKind::Supervisor, sim::kNoObject, std::string(n), s, {1, 1, 1}});
}

} // namespace oe::legacy_api
