#pragma once
// Helpers shared by the parts of the SDL_GPU renderer.

#include "shaders.generated.hpp"

#include <SDL3/SDL.h>

#include <cstring>

namespace oe::drivers {

inline SDL_GPUShader* make_shader(SDL_GPUDevice* device, const shaders::ShaderCode& code,
                                  SDL_GPUShaderStage stage) {
    const bool msl = (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_MSL) != 0;
    SDL_GPUShaderCreateInfo info{};
    if (msl) {
        info.code = reinterpret_cast<const Uint8*>(code.msl);
        info.code_size = std::strlen(code.msl);
        info.entrypoint = "main0";
        info.format = SDL_GPU_SHADERFORMAT_MSL;
    } else {
        info.code = code.spirv;
        info.code_size = code.spirv_size;
        info.entrypoint = "main";
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    }
    info.stage = stage;
    info.num_samplers = code.samplers;
    info.num_storage_textures = code.storage_textures;
    info.num_storage_buffers = code.storage_buffers;
    info.num_uniform_buffers = code.uniform_buffers;
    return SDL_CreateGPUShader(device, &info);
}

} // namespace oe::drivers
