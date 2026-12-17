#pragma once
// When a client asks the server for the picked command's targets (the target highlight, D-131;
// docs/multiplayer.md "Target highlight"). Only while a command that wants a target is picked;
// nothing at all otherwise. A request goes out at once when the command or the units change,
// again when the view has moved by a good part of its radius (at most every kMinSeconds), and
// otherwise every kRefreshSeconds, because the world changes under a still camera (a person
// gets hurt, a fire starts). One request is out at a time; a changed command or selection does
// not wait for it, and an answer that is not the latest is dropped.

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::net {

class TargetRequestPacer {
  public:
    static constexpr double kRefreshSeconds = 0.5; // a still view: twice a second
    static constexpr double kMinSeconds = 0.25;    // a moving view: at most four times a second
    static constexpr double kTimeoutSeconds = 2.0; // an answer this late is given up on
    static constexpr float kMoveShare = 0.25f;     // "moved a lot": this share of the radius

    // Whether to send a request now for these; when it is, the serial to send with it.
    std::optional<std::uint32_t> due(double now, std::string_view command, std::span<const sim::ObjectId> units,
                                     Vec3 centre, float radius) {
        const bool changed = !asked_ || command != command_ ||
                             !std::equal(units.begin(), units.end(), units_.begin(), units_.end());
        if (!changed) {
            const double since = now - sent_;
            if (pending_ && since < kTimeoutSeconds) {
                return std::nullopt;
            }
            const float reach = kMoveShare * std::max(radius_, 1.0f);
            const float dx = centre.x - centre_.x, dy = centre.y - centre_.y;
            const bool moved = dx * dx + dy * dy > reach * reach || std::abs(radius - radius_) > reach;
            if (since < kMinSeconds || (!moved && since < kRefreshSeconds)) {
                return std::nullopt;
            }
        }
        asked_ = true;
        pending_ = true;
        sent_ = now;
        command_.assign(command);
        units_.assign(units.begin(), units.end());
        centre_ = centre;
        radius_ = radius;
        return ++serial_;
    }

    // An answer came with `serial`: whether it answers the latest request (else drop it).
    bool answered(std::uint32_t serial) {
        if (serial != serial_ || !asked_) {
            return false;
        }
        pending_ = false;
        return true;
    }

    // Target mode is over: the next due() asks at once, and answers still on their way are dropped.
    void reset() {
        asked_ = false;
        pending_ = false;
        command_.clear();
        units_.clear();
    }

    bool pending() const { return pending_; }
    std::uint32_t serial() const { return serial_; }

  private:
    bool asked_ = false, pending_ = false;
    double sent_ = 0;
    std::uint32_t serial_ = 0;
    std::string command_;
    std::vector<sim::ObjectId> units_;
    Vec3 centre_{};
    float radius_ = 0;
};

} // namespace oe::net
