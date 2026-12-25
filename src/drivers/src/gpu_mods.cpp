#include "gpu_mods.hpp"

#include "gpu_common.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <unordered_map>

namespace oe::drivers {
namespace {

struct Live {
    std::string mod, stage;
    const shaders::ShaderCode* builtin = nullptr;
    SDL_GPUShaderStage kind = SDL_GPU_SHADERSTAGE_VERTEX;
};

struct Device {
    GpuModState* state = nullptr;
    std::unordered_map<SDL_GPUShader*, Live> live;
    // Built-in shaders made for a retry; released with the device.
    std::map<const shaders::ShaderCode*, SDL_GPUShader*> fallbacks;
};

std::mutex g_mutex;
std::map<SDL_GPUDevice*, Device> g_devices;

Device* find_device(SDL_GPUDevice* device) {
    const auto it = g_devices.find(device);
    return it == g_devices.end() ? nullptr : &it->second;
}

bool refused(const GpuModState& state, const std::string& mod) {
    return std::find(state.refused.begin(), state.refused.end(), mod) != state.refused.end();
}

void refuse(GpuModState& state, const std::string& mod, const std::string& stage, const std::string& why) {
    if (refused(state, mod)) {
        return;
    }
    state.refused.push_back(mod);
    state.messages.push_back({mod, stage, why + "; this mod's shaders are not used", true});
    state.refusals_new = true;
}

const BuiltinStage* stage_of(const shaders::ShaderCode& code) {
    for (const BuiltinStage& s : builtin_stages()) {
        if (s.spirv.data() == code.spirv) {
            return &s;
        }
    }
    return nullptr;
}

} // namespace

void attach_mod_shaders(SDL_GPUDevice* device, GpuModState* state) {
    const std::lock_guard lock(g_mutex);
    g_devices[device].state = state;
}

void detach_mod_shaders(SDL_GPUDevice* device) {
    const std::lock_guard lock(g_mutex);
    if (Device* d = find_device(device)) {
        for (const auto& [code, shader] : d->fallbacks) {
            SDL_ReleaseGPUShader(device, shader);
        }
        g_devices.erase(device);
    }
}

SDL_GPUShader* make_mod_shader(SDL_GPUDevice* device, const shaders::ShaderCode& builtin,
                               SDL_GPUShaderStage kind) {
    const std::lock_guard lock(g_mutex);
    Device* d = find_device(device);
    if (!d || !d->state || d->state->set.stages.empty()) {
        return nullptr;
    }
    const BuiltinStage* own = stage_of(builtin);
    const ModShaderSet::Stage* mod = own ? d->state->set.find(own->name) : nullptr;
    if (!mod || refused(*d->state, mod->mod)) {
        return nullptr;
    }
    const ModShader& s = mod->shader;
    const shaders::ShaderCode code{s.spirv.data(), s.spirv.size(), s.msl.c_str(), s.samplers,
                                   0,              s.storage_buffers, s.uniform_buffers};
    SDL_GPUShader* shader = create_shader(device, code, kind);
    if (!shader) {
        refuse(*d->state, mod->mod, s.stage, std::string("the driver refused the shader: ") + SDL_GetError());
        return nullptr;
    }
    d->live[shader] = {mod->mod, s.stage, &builtin, kind};
    return shader;
}

void forget_mod_shader(SDL_GPUDevice* device, SDL_GPUShader* shader) {
    const std::lock_guard lock(g_mutex);
    if (Device* d = find_device(device)) {
        d->live.erase(shader);
    }
}

SDL_GPUGraphicsPipeline* create_graphics_pipeline(SDL_GPUDevice* device,
                                                  const SDL_GPUGraphicsPipelineCreateInfo* info) {
    SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device, info);
    if (pipeline) {
        return pipeline;
    }
    const std::string error = SDL_GetError();
    const std::lock_guard lock(g_mutex);
    Device* d = find_device(device);
    if (!d || !d->state) {
        return nullptr;
    }
    SDL_GPUGraphicsPipelineCreateInfo retry = *info;
    bool swapped = false;
    for (SDL_GPUShader** slot : {&retry.vertex_shader, &retry.fragment_shader}) {
        const auto it = d->live.find(*slot);
        if (it == d->live.end()) {
            continue;
        }
        refuse(*d->state, it->second.mod, it->second.stage, "the driver refused the pipeline: " + error);
        SDL_GPUShader*& fallback = d->fallbacks[it->second.builtin];
        if (!fallback) {
            fallback = create_shader(device, *it->second.builtin, it->second.kind);
        }
        if (!fallback) {
            return nullptr;
        }
        *slot = fallback;
        swapped = true;
    }
    return swapped ? SDL_CreateGPUGraphicsPipeline(device, &retry) : nullptr;
}

} // namespace oe::drivers
