#pragma once
// Studio in the viewer (docs/studio-plan.md): plays a film's replays, shows its cameras and values, runs
// the interface and the export. The viewer's loop calls it as it calls PhotoView.

#include "scene.hpp"
#include "shot_view.hpp"
#include "sim_view.hpp"
#include "studio_export.hpp"
#include "studio_interface.hpp"
#include "studio_state.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace oe::viewer {

class StudioView {
  public:
    // A film, or a replay to begin a new film with. Its first replay is loaded; map and mods come from it.
    static Result<std::unique_ptr<StudioView>> load(const std::string& path);
    ~StudioView();

    std::shared_ptr<const net::Replay> replay() const; // to join with (SimView::play)
    // After the join.
    void open(drivers::Renderer& gpu, Scene& scene, SimView& sim, ViewerAudio* audio,
              std::function<std::unique_ptr<ViewerAudio>()> offline_audio);
    void close(Scene& scene);

    // Once a frame before the scene is built: interface, playhead, replay clock, camera and world.
    // False: the player leaves (saved, or told to throw it away).
    bool frame(const drivers::InputFrame& input, std::uint32_t width, std::uint32_t height, float dt,
               Scene& scene, const MapStream& stream, SimView& sim, bool puddles);
    float world_dt() const { return world_dt_; } // replay seconds since the last frame, never negative
    float frame_dt() const { return frame_dt_; } // seconds the picture stands for (motion blur)
    bool jumped() const { return jumped_; }      // effects start anew (after SimView::restart_effects)
    ShotView& view() { return view_; }
    // The film's own lightning now, and whether it thunders (not while it is only shown).
    const std::vector<studio::Bolt>& bolts() const;
    bool bolts_heard() const { return export_ ? taking_ : state_.playing && !taking_; }

    // This frame is drawn at that size and taken (an export); the window shows list() now and then.
    bool taking() const { return taking_; }
    // All models and textures in view are there: an export waits for them.
    void set_settled(bool settled) { settled_ = settled; }
    std::uint32_t picture_width() const { return width_; }
    std::uint32_t picture_height() const { return height_; }
    void take(const Result<model::Image>& picture);
    // What sound the frame's world makes and where: the preview's or the export's.
    ViewerAudio* audio() const;

    const render::UiDrawList& list() const;         // the interface, or the export's progress
    const render::UiDrawList& picture_list() const; // titles and fade, drawn into a taken picture
    // Where in the window the picture is; its size is what the scene is drawn at while not taking.
    render::FrameParams::Part part() const;
    bool typing() const { return interface_.typing(); }
    bool exporting() const { return export_ != nullptr; }

  private:
    struct Query; // studio::SceneQuery over the replay's client and the map
    struct Data;  // the implementation's own

    void say(std::string text);
    void answer(const Scene& scene);
    void save();
    void autosave();
    void append_replays();
    // Whether the game plays this file now; if not it is loaded and switched to as soon as it is there.
    bool ensure_replay(const std::string& path, SimView& sim);
    // The replay to `time`, taken in by the client; false while the client has no state of it.
    bool move_replay(double time, SimView& sim);
    void show(const studio::ClipView& clip, bool looks, Scene& scene, SimView& sim);
    void preview(const drivers::InputFrame& input, float dt, Scene& scene, SimView& sim);
    // The preview of a crossfade: the outgoing clip's pictures are drawn once, when the playhead gets there,
    // and laid over the incoming clip. True: this frame is one of them.
    bool draw_outgoing(const drivers::InputFrame& input, Scene& scene, SimView& sim);
    void show_outgoing(); // over the picture, for the interface
    void start_export(const StudioExportSettings& settings);
    void export_frame(Scene& scene, SimView& sim);
    void end_export(std::string message);

    StudioState state_;
    StudioInterface interface_;
    ShotView view_;
    std::unique_ptr<StudioExport> export_;
    std::unique_ptr<Data> data_;
    float world_dt_ = 0, frame_dt_ = 0;
    bool jumped_ = false, taking_ = false, settled_ = false;
    std::uint32_t width_ = 0, height_ = 0;
};

} // namespace oe::viewer
