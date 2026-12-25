#pragma once

#include "oe/sim/nav_mesh.hpp"
#include "oe/sim/world.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace oe::sim {

// Workers see only immutable mesh data and copied requests. Standing spots are
// resolved in mover order before dispatch so crowded moves still run in parallel.
class WalkBatch {
  public:
    ~WalkBatch();
    void begin(std::size_t world_size);
    void add(std::uint32_t slot, ObjectId id, MoverClass cls, Vec3 from, Vec3 order_target, Vec3 target,
             bool allow_partial = true);
    void run(const NavMesh& mesh, NavMeshScratch& scratch);
    std::optional<Vec3> planned_target(const Mover& mover, Vec3 from, Vec3 order_target) const;
    bool route(const NavMesh& mesh, const Mover& mover, Vec3 from, Vec3 target,
               NavMeshScratch& scratch, std::vector<Vec3>& out, bool allow_partial = false);

  private:
    struct Job {
        ObjectId id{};
        MoverClass cls{};
        Vec3 from{}, order_target{}, target{};
        bool allow_partial = false;
        std::vector<Vec3> points;

        void search(const NavMesh& mesh, NavMeshScratch& scratch);
    };
    void worker();
    void drain(NavMeshScratch& scratch);

    std::vector<Job> jobs_;
    std::vector<std::size_t> by_slot_;
    std::size_t count_ = 0;
    const NavMesh* mesh_ = nullptr;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::atomic<std::size_t> next_{0};
    std::size_t active_ = 0;
    bool stop_ = false;
    std::vector<std::jthread> workers_;
};

} // namespace oe::sim
