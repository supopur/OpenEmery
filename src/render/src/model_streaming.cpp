#include "oe/render/model_streaming.hpp"

#include <algorithm>

namespace oe::render {
namespace {

constexpr std::uint64_t kFirstGuess = std::uint64_t{2} << 20; // bytes of a group before any was loaded
constexpr std::size_t kRanked = 512;                          // looked up per ranking
// A group replaces another only if it looks this much larger (squared), or a camera on the line
// between two would load both again and again.
constexpr float kWorthIt = 1.5f;

} // namespace

ModelStreaming::Id ModelStreaming::add() {
    groups_.emplace_back();
    stale_ = true;
    return static_cast<Id>(groups_.size() - 1);
}

void ModelStreaming::add_place(Id group, Vec3 middle, float radius) {
    groups_[group].places.push_back({middle, std::max(radius * radius, 1.0f)});
    stale_ = true;
}

void ModelStreaming::pin(Id group) {
    if (!groups_[group].pinned) {
        groups_[group].pinned = true;
        stale_ = true;
        next_victim_ = victims_.size(); // it may be among them
    }
}

std::uint64_t ModelStreaming::guess(const Group& group) const {
    return group.bytes ? group.bytes : known_ ? known_bytes_ / known_ : std::min(kFirstGuess, budget / 16);
}

bool ModelStreaming::sweep(bool whole) {
    if (at_ == 0) {
        eye_ = swept_from_;
    }
    std::size_t looked = 0;
    while (at_ < groups_.size()) {
        Group& g = groups_[at_++];
        float best = 0;
        for (const Place& p : g.places) {
            const float x = p.middle.x - eye_.x, y = p.middle.y - eye_.y, z = p.middle.z - eye_.z;
            best = std::max(best, p.radius2 / std::max(x * x + y * y + z * z, p.radius2));
        }
        g.importance = best;
        looked += g.places.size() + 1;
        if (!whole && looked >= places_per_update) {
            break;
        }
    }
    if (at_ < groups_.size()) {
        return false;
    }
    at_ = 0;
    return true;
}

void ModelStreaming::rank() {
    wanted_.clear();
    victims_.clear();
    for (Id i = 0; i < groups_.size(); ++i) {
        const Group& g = groups_[i];
        if (g.state == State::Out) {
            wanted_.push_back(i);
        } else if (g.state == State::In && !g.pinned) {
            victims_.push_back(i);
        }
    }
    const auto keep = [](std::vector<Id>& list, std::size_t count, auto before) {
        count = std::min(count, list.size());
        std::partial_sort(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(count), list.end(), before);
        list.resize(count);
    };
    keep(wanted_, std::max(kRanked, in_flight), [&](Id a, Id b) {
        const Group &x = groups_[a], &y = groups_[b];
        return x.pinned != y.pinned           ? x.pinned
               : x.importance != y.importance ? x.importance > y.importance
                                              : a < b;
    });
    keep(victims_, kRanked, [&](Id a, Id b) {
        const Group &x = groups_[a], &y = groups_[b];
        return x.importance != y.importance ? x.importance < y.importance : a < b;
    });
    next_ = next_victim_ = 0;
    ranked_ = true;
    full_ = false;
}

void ModelStreaming::update(Vec3 eye, std::uint64_t resident, bool whole, std::vector<Id>& load,
                            std::vector<Id>& drop) {
    if (complete() && resident <= budget) {
        return;
    }
    const bool moved = eye.x != swept_from_.x || eye.y != swept_from_.y || eye.z != swept_from_.z;
    // While a sweep is on its way it keeps the place it started from.
    if (at_ != 0 || moved || stale_ || (ranked_ && next_ >= wanted_.size() && coming_ == 0)) {
        if (at_ == 0) {
            swept_from_ = eye;
            stale_ = false;
        }
        if (sweep(whole)) {
            rank();
        }
    }
    if (!ranked_) {
        return;
    }
    const auto next_victim = [&]() -> Group* {
        for (; next_victim_ < victims_.size(); ++next_victim_) {
            Group& v = groups_[victims_[next_victim_]];
            if (v.state == State::In && !v.pinned) {
                return &v;
            }
        }
        return nullptr;
    };
    const auto let_go = [&](Group& victim) {
        drop.push_back(victims_[next_victim_++]);
        victim.state = State::Out;
        --in_;
        ++drops_;
        resident -= std::min(resident, victim.bytes);
    };
    // What arrived was larger than guessed.
    while (resident > budget) {
        Group* victim = next_victim();
        if (!victim) {
            break;
        }
        let_go(*victim);
    }
    while (next_ < wanted_.size() && coming_ < in_flight) {
        Group& g = groups_[wanted_[next_]];
        if (g.state != State::Out) {
            ++next_;
            continue;
        }
        const std::uint64_t need = guess(g);
        if (!g.pinned && resident + coming_bytes_ + need > budget) {
            Group* victim = next_victim();
            if (!victim || g.importance <= victim->importance * kWorthIt) {
                full_ = true;
                return;
            }
            let_go(*victim);
            continue;
        }
        g.state = State::Coming;
        g.expected = need;
        coming_bytes_ += need;
        ++coming_;
        load.push_back(wanted_[next_++]);
    }
}

void ModelStreaming::finished(Id group, std::uint64_t bytes) {
    Group& g = groups_[group];
    if (g.state != State::Coming) {
        return;
    }
    g.state = State::In;
    coming_bytes_ -= g.expected;
    stale_ |= --coming_ == 0; // the ranking knew neither what came nor how large it is
    ++in_;
    ++loads_;
    if (g.bytes == 0) {
        ++known_;
    }
    known_bytes_ += bytes;
    known_bytes_ -= g.bytes;
    g.bytes = std::max<std::uint64_t>(bytes, 1);
    known_bytes_ += g.bytes - bytes;
}

} // namespace oe::render
