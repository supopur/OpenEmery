#pragma once
// GPU renderer and window, backed by SDL3 and SDL_GPU (Metal, Vulkan or D3D12).
//
// Callers see no SDL types. Resources are referred to by handles. A renderer
// either owns a window (interactive) or has none (offscreen, for screenshots).

#include "oe/core/result.hpp"
#include "oe/model/image.hpp"
#include "oe/model/texture.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace oe::drivers {

enum class Key : std::uint8_t {
    W,
    A,
    S,
    D,
    Q,
    E,
    R,
    F,
    Up,
    Down,
    Left,
    Right,
    PageUp,
    PageDown,
    Space,
    Shift,
    Escape,
    N,
    P,
    Count
};

// Input gathered since the previous poll.
struct InputFrame {
    bool quit = false;
    float mouse_dx = 0, mouse_dy = 0; // pixels
    float wheel = 0;                  // scroll steps, positive away from the user
    bool left_button = false, right_button = false, middle_button = false;
    bool held[static_cast<int>(Key::Count)] = {};
    bool pressed[static_cast<int>(Key::Count)] = {}; // went down since the last poll

    bool is_held(Key k) const { return held[static_cast<int>(k)]; }
    bool was_pressed(Key k) const { return pressed[static_cast<int>(k)]; }
};

struct RendererConfig {
    bool window = true;
    std::string title = "OpenEmery";
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    std::uint32_t msaa_samples = 4; // 1 disables multisampling; lowered if unsupported
};

// Instances of one mesh to draw in a frame.
struct DrawBatch {
    std::uint32_t mesh = 0;
    std::span<const Mat4> instances; // model-to-world transforms (affine)
};

class Renderer {
  public:
    static Result<std::unique_ptr<Renderer>> create(const RendererConfig& config);
    virtual ~Renderer() = default;

    // Name of the GPU backend in use (e.g. "metal", "vulkan").
    virtual std::string backend() const = 0;

    // Window only: reads pending window and input events.
    virtual void poll_input(InputFrame& input) = 0;
    virtual void set_title(const std::string& title) = 0;
    // Size of the drawing area in pixels.
    virtual void drawable_size(std::uint32_t& width, std::uint32_t& height) const = 0;

    // Textures. Block-compressed textures go to the GPU as they are; images get mipmaps.
    virtual Result<std::uint32_t> create_texture(const model::Texture& texture) = 0;
    virtual Result<std::uint32_t> create_texture(const model::Image& image) = 0;

    // Meshes. The materials are copied; a dynamic mesh may change its vertices later.
    virtual Result<std::uint32_t> create_mesh(const render::RenderMesh& mesh, bool dynamic = false) = 0;
    // Replaces the vertices of a dynamic mesh (same count as at creation).
    virtual void update_vertices(std::uint32_t mesh, std::span<const render::Vertex> vertices) = 0;

    // Draws a frame into the window and presents it.
    virtual Result<void> draw(const render::FrameParams& frame, std::span<const DrawBatch> batches) = 0;
    // Draws a frame offscreen and returns its pixels.
    virtual Result<model::Image> draw_to_image(const render::FrameParams& frame,
                                               std::span<const DrawBatch> batches, std::uint32_t width,
                                               std::uint32_t height) = 0;
};

} // namespace oe::drivers
