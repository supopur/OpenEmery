#version 450
#extension GL_GOOGLE_include_directive : require
// The soft edges of editor materials on the ground: ground.frag's slim lighting with material maps, blended.

#define BLEND 1
#define OE_MATERIALS 1
#include "mesh_fragment.glsl"
