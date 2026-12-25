// Built with OE_RAY_TRACING=OFF: the CPU tracer is used.
#include "oe/drivers/ray_device.hpp"

namespace oe::drivers {
std::unique_ptr<render::RayBackend> make_ray_device(std::string_view, std::string& reason) {
    reason = "Hardware ray tracing was not built in (OE_RAY_TRACING=OFF)";
    return {};
}
} // namespace oe::drivers
