#include "oe/drivers/paths.hpp"

#include <SDL3/SDL.h>

namespace oe::drivers {

std::string base_path() {
    const char* base = SDL_GetBasePath();
    return base ? std::string(base) : std::string();
}

} // namespace oe::drivers
