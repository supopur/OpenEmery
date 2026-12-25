#pragma once
// Hardware ray queries (Metal, or Vulkan 1.2 with KHR ray queries) as a render::RayBackend,
// on a queue of their own beside SDL_GPU.

#include "oe/render/ray_scene.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace oe::drivers {
// `adapter` is the name of the GPU that draws (Renderer::adapter_name); the device uses the same
// one where it can, otherwise the best discrete one. Returns null and says why if there is none.
std::unique_ptr<render::RayBackend> make_ray_device(std::string_view adapter, std::string& reason);
} // namespace oe::drivers
