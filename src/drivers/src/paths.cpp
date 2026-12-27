#include "oe/drivers/paths.hpp"

#include <SDL3/SDL.h>

#include <algorithm>

namespace oe::drivers {

std::string base_path() {
    const char* base = SDL_GetBasePath();
    return base ? std::string(base) : std::string();
}

std::uint64_t system_memory_bytes() {
    return static_cast<std::uint64_t>(std::max(SDL_GetSystemRAM(), 0)) << 20;
}

} // namespace oe::drivers
