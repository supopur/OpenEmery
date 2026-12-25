// Constants of ray tracing that C++ and GLSL must agree on. The only place they are written:
// C++ includes this file, and the shaders do too (tools/compile_shaders.py passes the include
// folder to glslangValidator). Only #define lines and comments, so that both languages read it.
#ifndef OE_RAY_SHARED_H
#define OE_RAY_SHARED_H

// The traced lighting texture: this many images of equal size, one below the other.
// 0 diffuse bounce and sun shadow, 1 reflection, 2 depth and normal, then emergency transfers.
#define OE_RAY_PLANES 6
// Vehicles with traced emergency lighting. Four half-size transfer tiles share a plane, so
// OE_RAY_PLANES is 3 + OE_RAY_VEHICLES / 4. cluster_expand.comp packs the tile number (one based)
// into a sixteenth of a lamp's shadow slot, so at most 15.
#define OE_RAY_VEHICLES 12

// Rays per compute group of triangle.query.
#define OE_RAY_GROUP 64
// Bindings of triangle.query, also the Metal buffer indices.
#define OE_RAY_BINDING_SCENE 0
#define OE_RAY_BINDING_RAYS 1
#define OE_RAY_BINDING_HITS 2
#define OE_RAY_BINDING_INSTANCES 3
#define OE_RAY_BINDING_FACES 4
#define OE_RAY_BINDING_MASKS 5
#define OE_RAY_BINDING_SUN 6
#define OE_RAY_BINDINGS 7

// What a ray may hit: standing scenery, things that move, panes (glass and water).
#define OE_RAY_MASK_STATIC 1
#define OE_RAY_MASK_DYNAMIC 2
#define OE_RAY_MASK_PANE 4
// Set in the instance number of a hit whose sun test found a blocker.
#define OE_RAY_SHADOW_BIT 0x80000000
// "No alpha mask": an opaque triangle or instance.
#define OE_RAY_OPAQUE 0xffffffff
// Alpha-tested triangles are looked up in a bit mask of this many texels a side.
#define OE_RAY_ALPHA_SIDE 64
#define OE_RAY_ALPHA_WORDS 128

#define OE_RAY_MIN_DISTANCE 0.25
// The sun test starts this far before the hit and reaches this far.
#define OE_RAY_SUN_BIAS 0.4
#define OE_RAY_SUN_RANGE 6000.0

// Encoding of the lighting texture: colours are stored as sqrt(value / max), depth as
// log2(depth) / OE_RAY_DEPTH_LOG2_MAX in 16 bits.
#define OE_RAY_HDR_MAX 8.0
#define OE_RAY_TRANSFER_MAX 4.0
#define OE_RAY_DEPTH_LOG2_MAX 22.0

// The sky occlusion grid: it fades from ground level up to this height.
#define OE_RAY_AO_FADE_LOW 8.0
#define OE_RAY_AO_FADE_HIGH 155.0
#define OE_RAY_AO_STRENGTH 0.78

#endif
