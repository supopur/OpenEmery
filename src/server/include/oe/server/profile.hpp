#pragma once
// The values mods keep between games (`namespace OEProfile`, docs/sim.md "Economy and profile"):
// one file per mod, `<config folder>/profile/<mod>.toml`, beside the mod settings. The
// simulation holds the values; only this reads and writes the files.

#include "oe/server/mod_config.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <future>
#include <set>
#include <string>
#include <vector>

namespace oe::sim {
class Simulation;
}

namespace oe::server {

inline constexpr std::size_t kMaxProfileFileBytes = 4 * 1024 * 1024;
inline constexpr std::chrono::seconds kProfileSavePeriod{5};

class ProfileStore {
  public:
    // Reads every profile file into the simulation. A broken one is renamed to "<name>.broken"
    // and reported. `config_dir` empty: nothing is read or written, the values last one game.
    void load(const std::filesystem::path& config_dir, sim::Simulation& sim, const ConfigLog& log);
    // Once a tick: writes the mods whose values changed, on another thread, at most every
    // kProfileSavePeriod. Costs nothing while no mod keeps values.
    void update(const sim::Simulation& sim, const ConfigLog& log);
    // Writes what changed now, and waits for it (the end of a game, a change of map).
    void flush(const sim::Simulation& sim, const ConfigLog& log);

  private:
    struct Job {
        std::size_t mod = 0;
        std::filesystem::path path;
        std::string text;
    };
    std::vector<Job> changed(const sim::Simulation& sim);
    void collect(const ConfigLog& log); // the running write's failures: to be tried again

    std::filesystem::path dir_;
    std::vector<std::uint64_t> saved_; // by mod index: the changes the file holds
    std::set<std::string> blocked_;    // mods whose file must not be overwritten
    std::future<std::vector<std::size_t>> writing_; // the mods that could not be written
    std::chrono::steady_clock::time_point last_{};
};

} // namespace oe::server
