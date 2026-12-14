#version 450
#extension GL_GOOGLE_include_directive : require
// Overlays (decals, detail polygons): lit like other surfaces, blended over them
// by their alpha (texture alpha times vertex alpha).

#define BLEND 1
#include "mesh_fragment.glsl"
