#pragma once
// Developer debug HUD (Dear ImGui), D-086.
// See docs/debug-hud.md for the contract and panel rules.

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::drivers {
class ModShaderSession;
class Renderer;
struct RendererConfig;
} // namespace oe::drivers

namespace oe::render {
struct GraphicsSettings;
} // namespace oe::render

namespace oe::viewer {

class FireDemo;
class MapStream;
class Scene;
class RayView;
class SimView;
class ViewLights;
class ViewerAudio;
struct LightExtras;
struct LightProbe;

struct DebugContext {
    drivers::Renderer& gpu;
    Scene& scene;
    SimView& sim;                 // sim.game() is null without --sim
    FireDemo* fire = nullptr;     // the fire effects (fire_demo.hpp), if any
    ViewerAudio* audio = nullptr; // with --audio
    ViewLights* model_lights = nullptr;
    float dt = 0; // seconds since the last frame
    double frame_ms = 0;
    LightExtras* extras = nullptr;             // bloom, wet roads, fog (light_tuning.hpp)
    LightProbe* probe = nullptr;               // the GPU cost of the light features
    drivers::RendererConfig* config = nullptr; // vsync and waiting for the GPU
    bool* paused = nullptr;                    // the animation (Space)
    double* clip_time_ms = nullptr;            // back to 0 when the clip changes
    bool* debug_buttons = nullptr;
    bool* game_hud = nullptr; // show the game's interface; null when it is not loaded (--no-hud)
    // The one source of the graphics switches (render/graphics_settings.hpp); main applies it to the
    // scene every frame, so a panel changes it and nothing else. `graphics_file`: where Save writes.
    render::GraphicsSettings* graphics = nullptr;
    const std::filesystem::path* graphics_file = nullptr;
    RayView* rays = nullptr;
    drivers::ModShaderSession* mod_shaders = nullptr; // trust per mod
    bool* reload_mod_shaders = nullptr;               // set: load and build them again
    const MapStream* stream = nullptr; // the map's objects, for picking
};

class DebugHud {
  public:
    using DrawFn = std::function<void(DebugContext&)>;

    // menu: "View/Render", "Sim/Selection", ... (the part before '/' is the menu).
    void add_panel(std::string menu, DrawFn draw, bool open_by_default = false);
    // Opens the panel of that title ("Lights"), without case; false when there is none.
    bool open(std::string_view title);
    // Call between gpu.debug_ui_begin() and gpu.draw(). Does nothing when hidden.
    void frame(DebugContext& ctx);
    bool visible() const { return visible_; }
    void set_visible(bool visible) { visible_ = visible; }

  private:
    struct Panel {
        std::string menu;
        std::string title;
        DrawFn draw;
        bool open = false;
    };

    bool visible_ = false;
    std::vector<std::string> menus_;
    std::vector<Panel> panels_;
};

} // namespace oe::viewer
