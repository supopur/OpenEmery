#version 450
#extension GL_GOOGLE_include_directive : require
// Alpha-tested meshes: pixels below the material's alpha cutoff are discarded.

#define ALPHA_TEST 1
#include "mesh_fragment.glsl"
