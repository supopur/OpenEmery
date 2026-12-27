#pragma once
// Which models of a large map are kept in memory (docs/presentation.md "Model streaming"): those that
// matter most from where the camera is, as many as a budget holds. A map that fits the budget is loaded
// completely and never touched again. No loading happens here: update() says what to load and what to
// drop, the caller does it and reports back.

#include "oe/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace oe::render {

class ModelStreaming {
  public:
    using Id = std::uint32_t; // a group: everything drawn from one prototype
    enum class State : std::uint8_t { Out, Coming, In };

    std::uint64_t budget = std::uint64_t{4} << 30; // bytes of everything resident
    std::size_t in_flight = 256;                   // groups being loaded at once
    std::size_t places_per_update = 16384;         // looked at per update(), so that it costs the same always

    Id add();
    // A place where the group is drawn: the middle and radius of what stands there.
    void add_place(Id group, Vec3 middle, float radius);
    // Always loaded, whatever the budget says, and never dropped.
    void pin(Id group);
    bool pinned(Id group) const { return groups_[group].pinned; }
    State state(Id group) const { return groups_[group].state; }

    // Once a frame. `resident`: bytes held now, of these groups and of anything else under the same budget.
    // Appends what to load now, most important first (it is Coming until finished()), and what to
    // drop now (it is Out at once). `whole`: looks at every place in this call (while loading).
    void update(Vec3 eye, std::uint64_t resident, bool whole, std::vector<Id>& load, std::vector<Id>& drop);
    // A Coming group is there and holds this much.
    void finished(Id group, std::uint64_t bytes);

    // Everything is loaded.
    bool complete() const { return in_ == groups_.size(); }
    // Nothing is on its way and nothing more fits (or is left).
    bool settled() const { return complete() || (coming_ == 0 && at_ == 0 && !stale_ && full_); }
    std::size_t size() const { return groups_.size(); }
    std::size_t loaded() const { return in_; }
    std::uint64_t loads() const { return loads_; }
    std::uint64_t drops() const { return drops_; }

  private:
    struct Place {
        Vec3 middle;
        float radius2 = 0;
    };
    struct Group {
        std::vector<Place> places;
        std::uint64_t bytes = 0; // as last loaded; 0: not known
        std::uint64_t expected = 0; // while Coming: what it was counted as
        float importance = 0;       // squared: size over distance, of the most important place
        State state = State::Out;
        bool pinned = false;
    };
    bool sweep(bool whole); // true once every group was looked at
    void rank();
    std::uint64_t guess(const Group& group) const;

    std::vector<Group> groups_;
    std::vector<Id> wanted_, victims_; // of the last ranking, best first
    std::size_t next_ = 0, next_victim_ = 0;
    std::size_t at_ = 0; // the group the sweep goes on with
    Vec3 eye_{}, swept_from_{};
    std::size_t in_ = 0, coming_ = 0, known_ = 0;
    std::uint64_t known_bytes_ = 0, coming_bytes_ = 0, loads_ = 0, drops_ = 0;
    bool ranked_ = false, stale_ = true, full_ = false;
};

} // namespace oe::render
