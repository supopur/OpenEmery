#pragma once
#include "oe/core/result.hpp"
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct SDL_Process;

namespace oe::drivers {
// One fixed companion next to the game. Private pipes, no command shell.
// poll() reads a whole tab-separated response without blocking the menu.
class OnlineProcess {
  public:
    using Fields = std::vector<std::string>;
    static Result<std::unique_ptr<OnlineProcess>> start(const Fields& request);
    ~OnlineProcess();
    OnlineProcess(const OnlineProcess&) = delete;
    OnlineProcess& operator=(const OnlineProcess&) = delete;
    Result<void> send(const Fields& request);
    Result<std::optional<Fields>> poll();

  private:
    explicit OnlineProcess(SDL_Process* process) : process_(process) {}
    SDL_Process* process_;
    std::string pending_;
};
} // namespace oe::drivers
