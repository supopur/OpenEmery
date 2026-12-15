#pragma once
// Sound in the viewer (--audio): plays a map's Sound entities, the original
// game's ambient areas, around the camera, and the fires (audio::FireSounds).

#include "oe/model/fire.hpp"
#include "oe/render/camera.hpp"
#include "oe/vfs/vfs.hpp"

#include <memory>
#include <string>

namespace oe::viewer {

class ViewerAudio {
public:
    // Opens the audio device and starts reading the map's sounds in the
    // background. Null (after printing why) if there is no audio device.
    static std::unique_ptr<ViewerAudio> start(const vfs::Vfs& vfs, const std::string& map_path);
    virtual ~ViewerAudio() = default;

    // Once per frame: moves the listener with the camera, starts areas that have
    // loaded, and plays the fires of `fire` (null: none). `dt`: seconds since the
    // previous call.
    virtual void update(const render::OrbitCamera& camera, const model::FireFrame* fire, float dt) = 0;
};

} // namespace oe::viewer
