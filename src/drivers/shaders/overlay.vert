#version 450
#extension GL_GOOGLE_include_directive : require
// Overlays (decals, detail polygons): static meshes pulled towards the camera.

#define OVERLAY 1
#include "mesh_vertex.glsl"
