#pragma once

#include "scene.hpp"

namespace oe::viewer {

// What --light-compare draws of the lights, frame by frame in turn.
struct LightVariant {
    const char* name;
    std::uint8_t parts;
    bool enhanced;
    bool lamps = true;   // the fixed lamps from the lamp map, not the original's flat glow
    bool shadows = true; // the hero lights' real shadows
    bool bloom = true, wet = true, fog = true;
};
inline constexpr LightVariant kLightVariants[] = {
    {"none", 0, false},
    {"enhanced", oe::render::kLightAllParts, true},
    {"no lamp map", oe::render::kLightAllParts, true, false},
    {"no light shadows", oe::render::kLightAllParts, true, true, false},
    {"no bloom", oe::render::kLightAllParts, true, true, true, false},
    {"no wet road", oe::render::kLightAllParts, true, true, true, true, false},
    {"no fog light", oe::render::kLightAllParts, true, true, true, true, true, false},
    {"legacy", oe::render::kLightAllParts, false},
    {"coronas", oe::render::kLightCoronas, false},
    {"lit polygons", oe::render::kLightPolygons, false},
    {"radiation", oe::render::kLightRadiation, false}};

// One measured benchmark frame.
struct FrameRecord {
    float t = 0; // position on the camera path; the second pass runs from 1 to 2
    double ms = 0, record_ms = 0, acquire_ms = 0, gpu_ms = 0, update_ms = 0, hud_ms = 0;
    std::uint32_t draws = 0, instances = 0, ui_draws = 0, ui_vertices = 0;
    std::uint64_t triangles = 0;
    std::uint32_t shadow_draws = 0, cache_tiles = 0, dynamic_casters = 0;
    std::uint64_t shadow_triangles = 0;
    bool rebaking = false, fading = false;
    std::uint64_t allocations_before = 0, allocations_after = 0, scene_allocations = 0;
    int variant = -1;    // --light-compare: index into kLightVariants
    double light_ms = 0; // CPU time to build the frame's lights
    std::uint64_t light_allocations = 0;
    std::uint32_t lit_objects = 0, coronas = 0, polygon_vertices = 0, radiation_vertices = 0;
    std::uint32_t surface_lights = 0; // the better look's, before the flash switches them
    double hero_ms = 0;               // CPU time to choose the hero lights and cull for them
    std::uint32_t heroes = 0, hero_casters = 0;
};

void stress_camera(Scene& scene, const render::Camera& start, const LightStress& stress, double t);
void benchmark_camera(Scene& scene, const render::Camera& start, bool map, double t);
void print_light_comparison(const std::vector<FrameRecord>& r, float from, float to, const char* heading);
void print_pass(const char* name, const std::vector<FrameRecord>& all, int pass, bool stress);

} // namespace oe::viewer
