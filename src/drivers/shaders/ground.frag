#version 450
#extension GL_GOOGLE_include_directive : require
// Editor materials that cover the ground completely (docs/presentation.md "Ground materials"): opaque, and
// always with material maps, so that the slim lighting can be used with them.

#define GROUND 1
#define OE_MATERIALS 1
#include "mesh_fragment.glsl"
