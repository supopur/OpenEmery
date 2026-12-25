#pragma once
// The mod shaders of one GPU device: make_shader() (gpu_common.hpp) takes a mod's program where the
// player's set has one, and create_graphics_pipeline() goes back to the built-in one when the driver
// refuses it. Nothing a mod ships can make a stage missing.

#include "oe/drivers/mod_shaders.hpp"
#include "shaders.generated.hpp"

#include <SDL3/SDL.h>

#include <string>
#include <vector>

namespace oe::drivers {

// What the driver refused, by mod, since the last take_refusals().
struct GpuModState {
    ModShaderSet set;
    std::vector<ModShaderMessage> messages; // the set's, then the driver's refusals
    std::vector<std::string> refused;       // mods
    bool refusals_new = false;
};

// `state` must outlive the device or be detached; replaces what was attached before.
void attach_mod_shaders(SDL_GPUDevice* device, GpuModState* state);
void detach_mod_shaders(SDL_GPUDevice* device);

// The mod's shader for this built-in stage, or null to use the built-in one.
SDL_GPUShader* make_mod_shader(SDL_GPUDevice* device, const shaders::ShaderCode& builtin,
                               SDL_GPUShaderStage stage);
// A built-in shader was created at this address: it is not a mod's any more.
void forget_mod_shader(SDL_GPUDevice* device, SDL_GPUShader* shader);

SDL_GPUGraphicsPipeline* create_graphics_pipeline(SDL_GPUDevice* device,
                                                  const SDL_GPUGraphicsPipelineCreateInfo* info);

} // namespace oe::drivers
