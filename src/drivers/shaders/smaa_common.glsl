// SMAA 1x, shared by the three passes (D-122, docs/presentation.md "Anti-aliasing").
// Based on SMAA (Enhanced Subpixel Morphological Antialiasing), reference implementation of
// Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez
// (https://github.com/iryoku/smaa, Copyright (C) 2013, MIT licence, third_party/smaa/LICENSE.txt):
// the algorithm and its constants are theirs; this is a port to Vulkan GLSL with the settings as
// uniforms. The above copyright notice and the permission notice of that licence apply to it.
//
// Conventions: texture coordinates have their origin at the top left (as the other full-screen
// passes), so the reference's D3D10 code applies unchanged, and the lookup textures are uploaded
// top row first. The picture SMAA works on is the tone-mapped one, sRGB encoded (the reference
// wants gamma-corrected colours for its luma edges). The vertex shader's offsets of the
// reference are computed in the fragment shaders: they are affine in the texture coordinate.

layout(set = 3, binding = 0) uniform SmaaUniforms {
    vec4 rt_metrics;  // 1 / width, 1 / height, width, height
    vec4 smaa_params; // x: edge threshold; y: local contrast adaptation factor;
                      // z: most search steps; w: most diagonal search steps (0: no diagonals)
    vec4 smaa_extra;  // x: corner rounding, 0..100 (100: corners are not looked at)
};
