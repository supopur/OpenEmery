#include "walk_batch.hpp"

#include "oe/sim/vec.hpp"

namespace oe::sim {

void WalkBatch::Job::search(const NavMesh& mesh, NavMeshScratch& scratch) {
    points.clear();
    const auto goal = mesh.nearest_passable(cls, target, 600, scratch);
    if (!goal) {
        return;
    }
    // A stranded spawn may walk to the nearest edge, never straight to the order.
    const auto start = mesh.nearest_passable(cls, from, 1200, scratch);
    if (start && mesh.find_path(cls, *start, *goal, scratch, points, allow_partial) &&
        distance_xy(*start, from) > 1) {
        points.insert(points.begin(), *start);
    }
}

WalkBatch::~WalkBatch() {
    std::lock_guard lock(mutex_);
    stop_ = true;
    changed_.notify_all();
}

// The mutex publishes the batch and protects its lifetime. Only the index
// needs to be atomic while participants drain the immutable request list.
void WalkBatch::drain(NavMeshScratch& scratch) {
    for (;;) {
        const auto i = next_.fetch_add(1, std::memory_order_relaxed);
        if (i >= count_) {
            return;
        }
        jobs_[i].search(*mesh_, scratch);
    }
}

void WalkBatch::worker() {
    NavMeshScratch scratch;
    std::unique_lock lock(mutex_);
    for (;;) {
        changed_.wait(lock, [&] { return stop_ || next_.load(std::memory_order_relaxed) < count_; });
        if (stop_) {
            return;
        }
        ++active_;
        lock.unlock();
        drain(scratch);
        lock.lock();
        if (--active_ == 0) {
            changed_.notify_all();
        }
    }
}

void WalkBatch::begin(std::size_t world_size) {
    std::lock_guard lock(mutex_);
    count_ = 0;
    by_slot_.resize(world_size);
}

void WalkBatch::add(std::uint32_t slot, ObjectId id, MoverClass cls, Vec3 from, Vec3 order_target, Vec3 target,
                    bool allow_partial) {
    if (count_ == jobs_.size()) {
        jobs_.emplace_back();
    }
    by_slot_[slot] = count_;
    auto& job = jobs_[count_++];
    job.id = id;
    job.cls = cls;
    job.from = from;
    job.order_target = order_target;
    job.target = target;
    job.allow_partial = allow_partial;
}

void WalkBatch::run(const NavMesh& mesh, NavMeshScratch& scratch) {
    std::unique_lock lock(mutex_);
    if (count_ < 2) {
        count_ = 0; // route() searches a lone order inline.
        return;
    }
    mesh_ = &mesh;
    next_.store(1, std::memory_order_relaxed); // reserve the first request for the caller
    while (workers_.size() < count_ - 1 && workers_.size() < 4) {
        workers_.emplace_back([this] { worker(); });
    }
    changed_.notify_all();
    lock.unlock();
    jobs_[0].search(mesh, scratch);
    drain(scratch);
    lock.lock();
    changed_.wait(lock, [&] { return active_ == 0; });
}

std::optional<Vec3> WalkBatch::planned_target(const Mover& mover, Vec3 from, Vec3 order_target) const {
    const auto index = mover.slot < by_slot_.size() ? by_slot_[mover.slot] : count_;
    if (index < count_ && jobs_[index].id == mover.id) {
        const auto& job = jobs_[index];
        if (job.from == from && job.order_target == order_target && job.cls == mover.params.mover_class) {
            return job.target;
        }
    }
    return std::nullopt;
}

bool WalkBatch::route(const NavMesh& mesh, const Mover& mover, Vec3 from, Vec3 target,
                      NavMeshScratch& scratch, std::vector<Vec3>& out, bool allow_partial) {
    // A skipped action or changed destination can leave unused jobs. Never
    // apply a speculative result unless all of its inputs still match.
    const auto index = mover.slot < by_slot_.size() ? by_slot_[mover.slot] : count_;
    if (index < count_ && jobs_[index].id == mover.id) {
        auto& job = jobs_[index];
        if (job.from == from && job.target == target && job.cls == mover.params.mover_class &&
            job.allow_partial == allow_partial) {
            job.id = kNoObject;
            out.swap(job.points);
            return !out.empty();
        }
    }
    Job job;
    job.cls = mover.params.mover_class;
    job.from = from;
    job.target = target;
    job.allow_partial = allow_partial;
    job.points.swap(out);
    job.search(mesh, scratch);
    job.points.swap(out);
    return !out.empty();
}

} // namespace oe::sim
