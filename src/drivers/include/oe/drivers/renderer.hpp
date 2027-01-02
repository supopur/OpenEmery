#pragma once
// GPU renderer and window, backed by SDL3 and SDL_GPU (Metal or Vulkan).
//
// Callers see no SDL types. Resources are referred to by handles. A renderer
// either owns a window (interactive) or has none (offscreen, for screenshots).
//
// A frame is drawn from a render::DrawList: visible instances grouped by mesh.
// Every (mesh, material) pair in it is one instanced draw call, so the cost
// follows the number of distinct meshes in view, not the number of objects.
// Lighting is linear and high dynamic range; the frame is tone-mapped at the end.
// Sun shadows come from a render::ShadowFrame (oe/render/shadows.hpp): the
// renderer draws its rectangles into the cached and dynamic shadow maps before the
// scene and samples them in the scene's lighting.
// Order within the scene pass: a depth pre-pass of the opaque surfaces (optional),
// the ground (RenderMesh::ground) and its overlays (materials with AlphaMode::Blend, by
// layer), the other opaque and alpha-tested surfaces and their overlays, then water (Shading::Water), which reads the terrain's heights. The scene
// pass also writes each pixel's distance from the eye; after it, particles
// (FrameParams::particles: fire, smoke, explosions) are drawn into the resolved
// image with soft edges against that distance, plus heat haze offsets that the
// tone-mapping pass applies.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/drivers/mod_shaders.hpp"
#include "oe/model/controls.hpp"
#include "oe/model/image.hpp"
#include "oe/model/text_input.hpp"
#include "oe/model/texture.hpp"
#include "oe/render/frame.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/mesh.hpp"
#include "oe/render/mesh_lod.hpp"
#include "oe/render/shadows.hpp"
#include "oe/render/texture_streaming.hpp"
#include "oe/render/water.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::drivers {

using Key = model::InputKey;
// What the player's keyboard has on that key, "Z" or "Left Ctrl"; UTF-8.
std::string key_label(Key key);

// How far the pointer may move with a button down and still click, in window points (the
// system's logical units, so the same hand movement on every display density).
inline constexpr float kClickSlop = 5;

// Input gathered since the previous poll.
// Tells scrolling that turns the camera (begun or going on with Alt / Option held) from scrolling that
// zooms. A touchpad keeps scrolling after the fingers are gone: that rest belongs to the swipe it came
// from, also when the key was let go first.
class ScrollTurn {
  public:
    // One scroll event, `time_ns` on any steady clock. True: it turns the camera.
    bool feed(bool alt, std::uint64_t time_ns);

  private:
    static constexpr std::uint64_t kPause = 100'000'000; // longer without scrolling: a new swipe
    std::uint64_t last_ = 0;
    bool turning_ = false;
};

struct InputFrame {
    bool quit = false;
    float mouse_dx = 0, mouse_dy = 0; // pixels
    float wheel = 0;                  // scroll steps, positive away from the user
    float wheel_x = 0; // sideways, positive to the right
    // Scrolling with Alt / Option held, instead of `wheel`: the way the fingers went, whatever the system's
    // scroll direction is; x positive to the right, y away from the user.
    float scroll_turn_x = 0, scroll_turn_y = 0;
    float pinch = 1;                  // a touchpad's pinch: how much apart the fingers got
    bool left_button = false, right_button = false, middle_button = false;
    float mouse_x = 0, mouse_y = 0; // cursor in drawable pixels from the top left
    bool pointer_active = false; // focused window with an absolute pointer, never a cleared frame
    // A button went down and up again within click_slop (a click, not a drag).
    float click_slop = kClickSlop; // kClickSlop in drawable pixels
    bool left_clicked = false, right_clicked = false;
    // Second click of a double click (the matching clicked flag is set too).
    bool left_double_clicked = false, right_double_clicked = false;
    // A button went down since the last poll (where: mouse_down_x/y of that button).
    bool left_pressed = false, right_pressed = false;
    float left_down_x = 0, left_down_y = 0, right_down_x = 0, right_down_y = 0; // drawable pixels
    bool held[static_cast<int>(Key::Count)] = {};
    bool pressed[static_cast<int>(Key::Count)] = {}; // went down since the last poll
    bool struck[static_cast<int>(Key::Count)] = {};  // the same with the system's key repeats, for menus

    bool is_held(Key k) const { return held[static_cast<int>(k)]; }
    bool was_pressed(Key k) const { return pressed[static_cast<int>(k)]; }

    model::ControlState controls{}; // bound gameplay actions, after the window and debug UI
    // Typing and editing keys, with repeats, in order; only while Renderer::set_text_input is on.
    std::vector<model::TextInputEvent> typed{};
    std::vector<std::string> dropped{}; // files and folders dropped onto the window from the system, UTF-8

    // A text field has the keyboard: no game key or hotkey sees anything.
    void claim_keyboard() {
        for (bool& k : held) k = false;
        for (bool& k : pressed) k = false;
        for (bool& k : struck) k = false;
        controls = {};
    }

    void bind_keys(const model::ControlMap& map);
    void bind_pointer(const model::ControlMap& map);

    bool debug_ui_mouse = false;    // ImGui wants the mouse this frame
    bool debug_ui_keyboard = false; // ImGui wants the keyboard this frame
};

// Each edge requests full speed along its axis. Positive X is right and positive Y is forward.
Vec2 edge_direction(const InputFrame& input, std::uint32_t width, std::uint32_t height);
// This frame's travel in fractions of the camera height above ground.
Vec2 edge_travel(const InputFrame& input, std::uint32_t width, std::uint32_t height, float dt, float speed);

// Shared across successive renderers on the main thread. The window outlives scene
// resources and GPU pipelines (including a change in MSAA between sessions).
class Window;
Result<std::shared_ptr<Window>> create_window(const std::string& title, int width, int height);
void show_error(const std::string& title, const std::string& message);
void configure_window(Window& window, bool fullscreen, int width, int height);

struct RendererConfig {
    ModShaderSet mod_shaders; // load_mod_shaders(); empty: the engine's own programs
    std::shared_ptr<Window> shared_window;
    bool window = true;
    std::string title = "OpenEmery";
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    std::uint32_t msaa_samples = 4; // 1 disables multisampling; lowered if unsupported
    bool vsync = true;              // false: present as fast as possible (for measuring)
    bool wait_for_gpu = false; // wait for the scene's GPU work every frame (measures GPU time with a window)
    // Draw the opaque surfaces' depth first, so that the shading pass (lighting,
    // shadow sampling) runs once per pixel instead of once per overlapping surface.
    bool depth_prepass = true;
    bool debug_ui = false; // create Dear ImGui context and backends (needs a window)
    // With debug_ui: the user interface is the program (oe-editor, docs/editor.md). ImGui windows
    // dock into each other and are scaled with the display.
    bool editor_ui = false;
    std::string ui_settings_file; // ImGui's window positions and layout (UTF-8); empty: not kept
    bool hidden_window = false;   // the window is never shown: for pictures with ui_to_image()
};

// The folder for a program's per-user files (created if missing), ending in a separator; UTF-8.
Result<std::string> preferences_folder(std::string_view program);
// Where the player finds what they made: `OpenEmery` in the system's own folder for videos or pictures (created
// if missing), ending in a separator; UTF-8. Where that fails: `videos` or `photos` of the preferences.
Result<std::string> videos_folder();
Result<std::string> pictures_folder();

// The light grid of a frame a little while ago (Renderer::cluster_stats).
struct ClusterStats {
    std::uint32_t clusters = 0; // of the grid; 0: no grid
    std::uint32_t lit = 0;      // with a light
    std::uint32_t full = 0;     // with more lights than a list holds, which drops some
    std::uint32_t most = 0;     // lights reaching one cluster
    std::uint32_t capacity = 0; // of a cluster's list
};

// Session-only inspection controls. Mip indices are relative to the resident texture.
struct DetailDebug {
    int mesh = 0; // 0: automatic, else this level + 1 for every mesh
    render::MeshLodThresholds lod;
    bool tint = false;
    bool shadow_lod = true;
    struct Sampling {
        int mip = -1; // automatic
        float bias = 0;
        int anisotropy = 8;
        bool linear_mips = true;
        bool operator==(const Sampling&) const = default;
    } sampling;
};

// What the last frame cost.
struct FrameStats {
    std::uint32_t lod_instances[render::kCardLevel + 1] = {}; // level 0 (full) first, picture cards last
    std::uint32_t scene_width = 0, scene_height = 0;
    bool sampler_failed = false;
    std::uint64_t streamed_bytes = 0;
    std::uint32_t draws = 0; // draw calls of the scene pass (pre-pass, overlays and water included)
    std::uint32_t prepass_draws = 0;
    std::uint32_t overlay_draws = 0;
    std::uint32_t water_draws = 0;
    std::uint32_t highlight_draws = 0; // the target highlight's (FrameParams::targets; 0 while none)
    std::uint32_t particle_draws = 0; // fire, smoke and explosion particles (one draw)
    std::uint32_t particles = 0;      // particle slots drawn
    std::uint32_t precip_draws = 0;   // rain, snow and splash draws (0 when nothing falls)
    std::uint32_t precip_particles = 0; // drops, flakes and splashes drawn
    std::uint32_t light_draws = 0;    // lit polygons, radiation quads and coronas of objects' lights
    std::uint32_t corona_slots = 0;   // corona sprites drawn (lit or not: the GPU decides)
    std::uint32_t light_bytes = 0;    // GPU memory of the lights' buffers and textures
    std::uint32_t lamp_map_bytes = 0, bloom_bytes = 0, fog_bytes = 0; // parts of light_bytes
    std::uint32_t smaa_bytes = 0; // GPU memory of SMAA's textures (0 while it is off)
    std::uint32_t sky_bytes = 0;  // GPU memory of the sky's map and noise
    std::uint32_t ssr_bytes = 0;  // GPU memory of the reflection pass's textures (0 while it is off)
    std::uint32_t instances = 0;                                      // visible instances
    std::uint64_t triangles = 0;
    std::uint32_t ui_draws = 0; // interface draws (render::UiDrawList batches)
    std::uint32_t ui_vertices = 0;
    std::uint32_t shadow_draws = 0;  // draw calls into shadow maps
    std::uint32_t shadow_passes = 0; // render passes into shadow maps
    std::uint64_t shadow_triangles = 0;
    double record_ms = 0;   // CPU: uploading per-frame data and recording draws
    double acquire_ms = 0;  // CPU waiting for a swapchain image (the GPU or display is the limit)
    double gpu_wait_ms = 0; // with RendererConfig::wait_for_gpu: waiting for the scene's GPU work (shadows
                            // included, tone mapping and presenting not)
};

class Renderer {
  public:
    static Result<std::unique_ptr<Renderer>> create(const RendererConfig& config);
    virtual ~Renderer() = default;

    // Name of the GPU backend in use (e.g. "metal", "vulkan").
    virtual std::string backend() const = 0;

    // Window only: reads pending window and input events.
    virtual void poll_input(InputFrame& input) = 0;
    // Starts a Dear ImGui frame (only when RendererConfig::debug_ui was true).
    virtual void debug_ui_begin() = 0;
    virtual void set_debug_ui_visible(bool) {}
    // Takes another set of mod shaders and makes the mesh, shadow, tone-mapping and interface
    // pipelines again. Stages of other passes (particles, fog, bloom, ...) change with the next scene.
    virtual void reload_mod_shaders(ModShaderSet) {}
    // What became of the mods' shaders, including what the driver refused.
    virtual const std::vector<ModShaderMessage>& mod_shader_messages() const {
        static const std::vector<ModShaderMessage> none;
        return none;
    }
    DetailDebug detail_debug;
    virtual void set_title(const char* title) = 0;
    // Hides the pointer and holds it: InputFrame::mouse_dx/dy go on without edges, also over the
    // debug interface.
    virtual void capture_mouse(bool on) { (void)on; }
    // Native cursors live until the renderer closes. Zero selects the system pointer.
    virtual std::uint32_t create_cursor(model::Image, int, int) { return 0; }
    virtual void show_cursor(bool, std::uint32_t = 0) {}
    // Turns text entry on or off (and with it InputFrame::typed).
    virtual void set_text_input(bool on) { (void)on; }
    // Size of the drawing area in pixels.
    virtual void drawable_size(std::uint32_t& width, std::uint32_t& height) const = 0;

    // Textures. Color textures are sRGB-encoded (decoded to linear when sampled);
    // pass srgb = false for data such as normal maps. Block-compressed textures go
    // to the GPU as they are; images get mipmaps.
    virtual Result<std::uint32_t> create_texture(const model::Texture& texture, bool srgb = true) = 0;
    virtual Result<std::uint32_t> create_texture(const model::Image& image, bool srgb = true) = 0;
    // A colour texture (srgb = false: a data map) for meshes of the scene, with its mips: the GPU holds only the levels the
    // screen needs, loaded as the camera comes closer (docs/presentation.md "Texture streaming"). The
    // renderer keeps `source` for that. Only for textures drawn through meshes of a DrawList.
    virtual Result<std::uint32_t> create_streamed_texture(std::shared_ptr<render::TextureSource> source,
                                                                bool srgb = true) {
        const auto all = source->fetch(true);
        return all ? create_texture(*all, srgb) : Result<std::uint32_t>(make_error("texture cannot be read"));
    }

    // Meshes. The materials are copied. A mesh with skinned_vertices is skinned on
    // the GPU from a bone palette (see allocate_bones). A dynamic mesh may change
    // its vertices later.
    virtual Result<std::uint32_t> create_mesh(const render::RenderMesh& mesh, bool dynamic = false) = 0;
    // Replaces the vertices of a dynamic, unskinned mesh (same count as at creation).
    virtual void update_vertices(std::uint32_t mesh, std::span<const render::Vertex> vertices) = 0;

    // Frees a texture or a mesh, at any time: for what is made and thrown away at run time, such as the
    // editor's thumbnails and the models of a streamed map. No later frame may draw it: the handle of a
    // mesh is given to another one some frames later.
    virtual void destroy_texture(std::uint32_t texture) { (void)texture; }
    // A texture whose pixels change while it is shown (a video, such as the supervisor window's clips):
    // RGBA8, one level, sampled as it is stored (as the interface's pictures are). Freed with
    // destroy_texture(). update_stream_texture() hands it a new picture (width * height * 4 bytes, rows top
    // to bottom), which goes to the GPU with the next frame drawn; the renderer copies the bytes at once,
    // so the caller may reuse its buffer. Neither allocates once the texture exists.
    // Redirect a material texture independently. A zero replacement clears only this source.
    virtual void set_movie_texture(std::uint32_t, std::uint32_t) {}
    virtual Result<std::uint32_t> create_stream_texture(std::uint32_t width, std::uint32_t height,
                                                        bool srgb = false) {
        (void)srgb;
        (void)width;
        (void)height;
        return make_error("stream textures are not supported");
    }
    // A stream texture as an ImTextureID for draw_ui(), borrowed until destroy_texture.
    virtual std::uint64_t stream_ui_image(std::uint32_t) const { return 0; }
    virtual void update_stream_texture(std::uint32_t texture, std::span<const std::uint8_t> rgba) {
        (void)texture;
        (void)rgba;
    }
    virtual void destroy_mesh(std::uint32_t mesh) { (void)mesh; }
    // Frees every mesh, texture and bone palette made since the renderer started, and the terrain's
    // heights: for loading something else in the same run (the editor's maps). Pictures for the
    // interface stay. No handle from before may be used again.
    virtual void release_scene() {}

    // Pictures for the user interface (RendererConfig::debug_ui): shown as they are, returned as
    // an ImTextureID for ImGui::Image until destroyed. Destroying one that this frame already shows
    // is allowed: it is freed when the next interface frame begins.
    virtual Result<std::uint64_t> create_ui_image(const model::Image& image) = 0;
    virtual void destroy_ui_image(std::uint64_t image) = 0;

    // The system's clipboard, UTF-8.
    virtual std::string clipboard() { return {}; }
    virtual void set_clipboard(const std::string& text) { (void)text; }

    // The system's folder dialog (window only). It does not block: the answer, if any, comes from
    // take_chosen_folder() on a later frame (UTF-8).
    virtual void choose_folder(const std::string& start) { (void)start; }
    virtual std::optional<std::string> take_chosen_folder() { return std::nullopt; }
    // The system's dialog for one file with `extension` ("glb"); the answer comes from
    // take_chosen_folder() too. `kind` names the files in the dialog.
    virtual void choose_file(const std::string& start, const char* kind, const char* extension) {
        (void)start, (void)kind, (void)extension;
    }

    // The name of the GPU that draws, for ray tracing to use the same one. Empty if unknown.
    virtual std::string adapter_name() const { return {}; }
    // Sky occlusion of the ground (render::RayOcclusion): side x side cells {height, occlusion}
    // from `origin`, `step` apart. side 0 removes it; release_scene() does too.
    virtual void set_ray_occlusion(std::span<const Vec2> cells, Vec2 origin, float step, std::uint32_t side) {
        (void)cells, (void)origin, (void)step, (void)side;
    }

    // The terrain's heights, for the depth of the water (render::build_height_texture).
    // Without them water is drawn as if it were deep everywhere.
    virtual Result<void> set_terrain_heights(const render::HeightTexture& heights) = 0;

    // Bone palettes for skinned meshes: `count` consecutive model-space bone
    // transforms. Returns the first bone, which instances name in bone_base.
    virtual Result<std::uint32_t> allocate_bones(std::uint32_t count) = 0;
    // The palettes as the client holds them, three affine rows per bone. Copy before the next
    // allocation, which may move them.
    virtual std::span<const float> bone_rows() const { return {}; }
    // Sets bones first .. first + bones.size(); uploaded with the next frame.
    virtual void update_bones(std::uint32_t first, std::span<const Mat4> bones) = 0;

    // Draws a frame into the window and presents it. Without `shadows` (or with
    // shadows off) nothing is shadowed.
    virtual Result<void> draw(const render::FrameParams& frame, const render::DrawList& list,
                              const render::ShadowFrame* shadows = nullptr) = 0;
    // Draws a frame offscreen and returns its pixels.
    virtual Result<model::Image> draw_to_image(const render::FrameParams& frame, const render::DrawList& list,
                                               std::uint32_t width, std::uint32_t height,
                                               const render::ShadowFrame* shadows = nullptr) = 0;
    // Draws a frame offscreen and waits until the GPU has finished it: for
    // measuring the GPU's work without a window or the display's pacing. With set_pipelined it waits
    // for the frame before instead, so that the CPU and the GPU work at the same time as in a window.
    virtual Result<void> draw_and_wait(const render::FrameParams& frame, const render::DrawList& list,
                                       std::uint32_t width, std::uint32_t height,
                                       const render::ShadowFrame* shadows = nullptr) = 0;
    virtual void set_pipelined(bool pipelined) { (void)pipelined; }

    // Views shown inside the user interface (RendererConfig::debug_ui). Draws a frame into the
    // renderer's picture number `view` (below kViews) and returns it as an ImTextureID for
    // ImGui::Image, valid until the next call for that view. Call between debug_ui_begin() and
    // the call that presents or saves the interface.
    static constexpr std::uint32_t kViews = 4;
    // A view can also be sampled by the game's UiDrawList, without a GPU readback.
    // These are reserved handles, not owned textures. Never use one in the view drawing itself.
    static constexpr std::uint32_t view_texture(std::uint32_t view) { return 0xffff0000u + view; }
    virtual Result<std::uint64_t> draw_to_view(std::uint32_t view, const render::FrameParams& frame,
                                               const render::DrawList& list, std::uint32_t width,
                                               std::uint32_t height,
                                               const render::ShadowFrame* shadows = nullptr) = 0;
    // Presents the user interface alone: what draw() does for a program whose scene is shown
    // through draw_to_view().
    virtual Result<void> draw_ui() = 0;
    // Ends the interface's frame into an offscreen picture of the window's size instead.
    virtual Result<model::Image> ui_to_image() = 0;

    virtual const FrameStats& stats() const = 0;
    // For developers: reads the light grid back without waiting, so the answer is some frames old.
    virtual ClusterStats cluster_stats() { return {}; }
    // Wait for the GPU in every frame drawn to the window, which makes stats().gpu_wait_ms its
    // time (RendererConfig::wait_for_gpu).
    virtual void set_wait_for_gpu(bool wait) { (void)wait; }
    // Present with the display or as fast as possible (RendererConfig::vsync); window only.
    virtual void set_vsync(bool vsync) { (void)vsync; }
    // Between frames. Use the highest supported count up to the request. Failure leaves the
    // old scene pipelines and targets intact. msaa_samples() reports the actual count.
    virtual Result<void> set_msaa_samples(std::uint32_t samples) = 0;
    virtual std::uint32_t msaa_samples() const = 0;
    // The scene is drawn at this part of the output's width and height (0.25..1) and enlarged; the
    // interface stays sharp. From the next frame on.
    virtual void set_render_scale(float scale) { (void)scale; }
    virtual bool depth_prepass() const { return false; }
    virtual void set_depth_prepass(bool enabled) { (void)enabled; }
};

} // namespace oe::drivers
