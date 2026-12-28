#pragma once

#include "oe/core/result.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

struct SDL_Process;

namespace oe::drivers {

// A helper program without a window or console, its output thrown away. Killed if it still runs when
// this goes.
class BackgroundProcess {
  public:
    // `arguments`: the program's path first, UTF-8.
    static Result<std::unique_ptr<BackgroundProcess>> start(const std::vector<std::string>& arguments);
    ~BackgroundProcess();
    BackgroundProcess(const BackgroundProcess&) = delete;
    BackgroundProcess& operator=(const BackgroundProcess&) = delete;
    std::optional<int> exit_code(); // empty: still running

  private:
    explicit BackgroundProcess(SDL_Process* process) : process_(process) {}
    SDL_Process* process_;
    std::optional<int> code_;
};

} // namespace oe::drivers
