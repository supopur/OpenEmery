#pragma once
// Pictures of vehicles and people drawn from their models, for the new interface (docs/presentation.md
// "Unit pictures"). A hidden run of this program draws them once; a baked mod brings its own.

#include "assets.hpp"

#include "oe/drivers/background_process.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/model/ui.hpp"

#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

class Scene;

// One live view of the selected unit, using the map's GPU assets while the panel is open.
class VehiclePreview {
  public:
    VehiclePreview(AssetLoader& loader, GpuAssets& assets, drivers::Renderer& renderer, bool interactive);
    ~VehiclePreview();
    // Empty path closes the view. Zero asks the HUD to draw its normal picture.
    std::uint32_t draw(const std::string& path, float aspect, double seconds);

  private:
    void clear();
    AssetLoader& loader_;
    GpuAssets& assets_;
    drivers::Renderer& renderer_;
    bool interactive_;
    std::string path_;
    std::future<std::shared_ptr<const Prototype>> loading_;
    std::shared_ptr<const Prototype> source_;
    std::shared_ptr<const Prototype> vehicle_;
    std::unique_ptr<Scene> scene_;
    double start_ = 0, last_ = -1;
    float aspect_ = 0;
};

// --unit-pictures: draws those of every unit that `folder` does not hold yet. `own`: for a bake, only of
// prototypes that the last mounted mod brings and under the names a mod ships them with.
int draw_unit_pictures(const vfs::Vfs& files, const drivers::RendererConfig& config, unsigned threads,
                       const std::filesystem::path& folder, bool own);

class UnitPictures {
  public:
    // `folders`: the game and the mods, as given to the program; `program`: this one (empty: draws nothing).
    UnitPictures(AssetLoader& loader, const model::UnitCatalog& catalog, const std::vector<std::string>& folders,
                 std::string program);

    // Where the pictures drawn here are kept.
    const std::filesystem::path& folder() const { return folder_; }
    // What a page shows for the prototype: a file of the mods, "unit:<name>" in folder(), or empty while
    // there is none.
    const std::string& find(const std::string& prototype);
    // Once a frame. True: pictures arrived, ask again.
    bool update(double now);

  private:
    std::string look(const std::string& prototype) const;

    AssetLoader& loader_;
    const model::UnitCatalog& catalog_;
    std::vector<std::string> folders_;
    std::string program_;
    std::filesystem::path folder_;
    std::unordered_map<std::string, std::string> found_;
    std::vector<std::string> missing_;
    std::unique_ptr<drivers::BackgroundProcess> helper_;
    bool started_ = false;
    double next_ = 0;
};

} // namespace oe::viewer
