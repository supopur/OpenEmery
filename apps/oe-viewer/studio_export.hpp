#pragma once
// Writing a film (docs/studio-plan.md "Export"): decides frame by frame what is drawn next, takes the
// pictures, blends crossfades, makes the sound and feeds drivers::VideoWriter.

#include "audio.hpp"
#include "oe/core/result.hpp"
#include "oe/drivers/video_writer.hpp"
#include "oe/model/image.hpp"
#include "oe/render/ui.hpp"
#include "oe/studio/evaluate.hpp"
#include "oe/vfs/vfs.hpp"
#include "studio_state.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace oe::viewer {

// The film's own sounds (music, voice) in an engine: the preview's or the export's.
class StudioSounds {
  public:
    explicit StudioSounds(audio::Engine& engine);
    ~StudioSounds(); // stops them
    // Once a frame with FilmFrame::sounds. Starts, stops, seeks and sets volumes; not `playing`: silence.
    void update(const studio::Project& project, const std::vector<studio::SoundState>& sounds, bool playing);

  private:
    friend class StudioExport;
    // Decodes all the film's files now; otherwise a file is decoded on a worker when first needed.
    void load(const studio::Project& project);

    struct Data;
    std::unique_ptr<Data> data_;
};

// One picture to draw.
struct StudioExportStep {
    std::size_t clip = 0; // index
    double clip_time = 0;
    double film_time = 0;
    float world_dt = 0;   // replay seconds since the step before, 0 at a new clip
    bool jump = false;    // a new clip or a jump in it: effects start anew
    float fade = 0;       // 0..1 towards black
};

class StudioExport {
  public:
    // `path`: the .mp4 or the folder. The film is copied. Sound of the world comes from `audio`, a
    // ViewerAudio::offline; null: only the film's own sounds.
    static Result<std::unique_ptr<StudioExport>> start(const studio::Project& project,
                                                       const StudioExportSettings& settings, std::string path,
                                                       std::unique_ptr<ViewerAudio> audio);
    ~StudioExport(); // unfinished: removes what was written

    std::uint32_t width() const;
    std::uint32_t height() const;
    // What to draw now; empty: all is drawn, call finish().
    std::optional<StudioExportStep> step() const;
    // The picture of step(), with titles and fade in it. Goes on to the next step.
    Result<void> picture(const model::Image& image);
    ViewerAudio* world_audio(); // to update() for every step, before picture()
    Result<void> finish();
    float done() const;          // 0..1
    double seconds_left() const; // negative: unknown

  private:
    struct Data;
    explicit StudioExport(std::unique_ptr<Data> data);
    std::unique_ptr<Data> data_;
};

// Titles and the fade of a film's moment into a picture of this size (pixels), laid out alike at every
// size. Adds to `list`.
class UiAssets;
void draw_titles(render::UiDrawList& list, UiAssets& assets, const studio::Project& project,
                 const std::vector<studio::TitleState>& titles, float fade, const render::UiRect& picture);

} // namespace oe::viewer
