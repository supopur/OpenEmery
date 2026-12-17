// Shared by the passes of the screen-space reflections (docs/presentation.md "Reflections", D-125):
// the one uniform block, and the camera's maths. A "depth" here is the distance along the camera's
// forward axis (what a perspective projection divides by); the scene's distance target holds the
// distance from the eye, which the first pyramid level turns into depth.

layout(set = 3, binding = 0) uniform Ssr {
    vec4 eye;             // xyz; w: which of the four pixels of a block the trace takes this frame, 0..3
    vec4 forward;         // xyz: the camera's; w: its near plane
    vec4 right;           // xyz: from the middle of the view to its right edge, at depth 1
    vec4 up;              // the same, to its top edge
    vec4 proj_right;      // xyz: the camera's right axis times the projection's x scale:
                          //   the screen's x in -1..1 is dot(point - eye, this) / depth
    vec4 proj_up;         // the same for y
    vec4 prev_eye;        // the camera of the frame before, for the history
    vec4 prev_forward;
    vec4 prev_proj_right;
    vec4 prev_proj_up;
    vec4 sky;             // rgb: what a ray that finds nothing sees; w: strength of the reflection
    vec4 sizes;           // xy: the frame; zw: the trace's texture (the pyramid's first level)
    vec4 trace_params;    // x: steps; y: longest ray (world units); z: thickness; w: thickness per depth
    vec4 shade;           // x: weight of the history; y: radiance limit; z: roughness cutoff; w: edge fade
    vec4 mode;            // x: pyramid levels; y: 1 when no reflection target is read; z: wetness (that
                          //   mode); w: pyramid pass: 1 reads the level below, 0 the distance target
    vec4 pass_size;       // pyramid pass: xy the level's size, zw what it reads
};

// The ray through a point of the frame (uv, y down), scaled to depth 1.
vec3 ray_of(vec2 uv) {
    vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return forward.xyz + right.xyz * ndc.x + up.xyz * ndc.y;
}

float depth_of_distance(float dist, vec2 uv) {
    return dist / length(ray_of(uv));
}

vec3 world_of_depth(vec2 uv, float depth) {
    return eye.xyz + ray_of(uv) * depth;
}

// Where a world point is seen from a camera: xy the frame's uv, z the depth.
vec3 project_from(vec3 world, vec3 from, vec3 fwd, vec3 pr, vec3 pu) {
    vec3 v = world - from;
    float depth = dot(v, fwd);
    vec2 ndc = vec2(dot(v, pr), dot(v, pu)) / max(depth, 1e-3);
    return vec3(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5, depth);
}

vec3 project_now(vec3 world) {
    return project_from(world, eye.xyz, forward.xyz, proj_right.xyz, proj_up.xyz);
}

vec3 project_before(vec3 world) {
    return project_from(world, prev_eye.xyz, prev_forward.xyz, prev_proj_right.xyz, prev_proj_up.xyz);
}

// A distance this large is the sky (the renderer clears it to 65000).
const float kSkyDistance = 60000.0;
