#pragma once
// "Pack mod": a mod as one .oemod file or as a folder without what it does not use, with the list of
// what would be left out before anything is written (docs/modding/packaging.md).

#include "oe/bake/mod_bake.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <future>
#include <mutex>
#include <string>
#include <vector>

namespace oe::drivers {
class Renderer;
}

namespace oe::editor_app {

class Log;

class PackageDialog {
  public:
    ~PackageDialog();
    // Opens for the mod in `mod`, over the folders `below` (the game's first), and starts looking for
    // what it does not use.
    void open(std::filesystem::path mod, std::vector<std::filesystem::path> below);
    bool is_open() const { return open_; }
    void draw(drivers::Renderer& renderer, Log& log);

  private:
    enum class Job { None, Check, Write };
    void start(Job job);
    std::filesystem::path target() const;
    void report_lists();

    bool open_ = false, folder_ = false, checked_ = false;
    std::filesystem::path mod_;
    std::vector<std::filesystem::path> below_;
    std::array<char, 1024> in_{};
    std::array<char, 256> name_{}, query_{};
    int list_ = 0;
    std::vector<std::size_t> rows_; // of the shown list, that match the search
    std::string rows_for_;
    bake::ModBakeReport report_;
    std::string message_;

    Job job_ = Job::None;
    std::future<bake::ModBakeReport> running_;
    std::atomic<bool> stop_{false};
    std::atomic<float> part_{0};
    std::mutex stage_lock_;
    std::string stage_;
};

} // namespace oe::editor_app
