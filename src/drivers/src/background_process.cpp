#include "oe/drivers/background_process.hpp"

#include <SDL3/SDL.h>

namespace oe::drivers {

Result<std::unique_ptr<BackgroundProcess>>
BackgroundProcess::start(const std::vector<std::string>& arguments) {
    std::vector<const char*> args;
    args.reserve(arguments.size() + 1);
    for (const auto& a : arguments) {
        args.push_back(a.c_str());
    }
    args.push_back(nullptr);
    auto* environment = SDL_CreateEnvironment(true);
    SDL_SetEnvironmentVariable(environment, "SDL_MAC_BACKGROUND_APP", "1", true); // no second Dock icon
    const auto props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args.data());
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, environment);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
#ifdef _WIN32
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true); // no console flashes
#endif
    auto* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    SDL_DestroyEnvironment(environment);
    if (!process) {
        return make_error(std::string("could not start the helper: ") + SDL_GetError());
    }
    return std::unique_ptr<BackgroundProcess>(new BackgroundProcess(process));
}

BackgroundProcess::~BackgroundProcess() {
    if (!exit_code()) {
        SDL_KillProcess(process_, true);
        SDL_WaitProcess(process_, true, nullptr);
    }
    SDL_DestroyProcess(process_);
}

std::optional<int> BackgroundProcess::exit_code() {
    int code = 0;
    if (!code_ && SDL_WaitProcess(process_, false, &code)) {
        code_ = code;
    }
    return code_;
}

} // namespace oe::drivers
