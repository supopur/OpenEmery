#pragma once
// Helpers shared by the parts of the SDL_GPU renderer.

#include "gpu_mods.hpp"
#include "shaders.generated.hpp"

#include <SDL3/SDL.h>

#include <cstring>

namespace oe::drivers {

inline SDL_GPUShader* create_shader(SDL_GPUDevice* device, const shaders::ShaderCode& code,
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

// Every graphics stage of the engine is made here, so that a mod can replace any of them.
inline SDL_GPUShader* make_shader(SDL_GPUDevice* device, const shaders::ShaderCode& code,
                                  SDL_GPUShaderStage stage) {
    if (SDL_GPUShader* mod = make_mod_shader(device, code, stage)) {
        return mod;
    }
    SDL_GPUShader* shader = create_shader(device, code, stage);
    forget_mod_shader(device, shader);
    return shader;
}

inline SDL_GPUComputePipeline* make_compute(SDL_GPUDevice* device, const shaders::ComputeCode& code) {
    const bool msl = (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_MSL) != 0;
    SDL_GPUComputePipelineCreateInfo ci{};
    ci.format = msl ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV;
    ci.code = msl ? reinterpret_cast<const Uint8*>(code.msl) : code.spirv;
    ci.code_size = msl ? std::strlen(code.msl) : code.spirv_size;
    ci.entrypoint = msl ? "main0" : "main";
    ci.num_readonly_storage_buffers = code.read_buffers;
    ci.num_readwrite_storage_buffers = code.write_buffers;
    ci.num_uniform_buffers = code.uniform_buffers;
    ci.threadcount_x = code.threads_x;
    ci.threadcount_y = code.threads_y;
    ci.threadcount_z = code.threads_z;
    return SDL_CreateGPUComputePipeline(device, &ci);
}

} // namespace oe::drivers
