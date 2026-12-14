#pragma once
// Sound in the viewer (--audio): plays a map's Sound entities, the original
// game's ambient areas, around the camera.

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
    // loaded.
    virtual void update(const render::OrbitCamera& camera) = 0;
};

} // namespace oe::viewer
