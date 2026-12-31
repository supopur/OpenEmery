#include "ball_preview.hpp"

#include "oe/materials/ball.hpp"

#include <exception>
#include <utility>

namespace oe::editor_app {
namespace {

// What the textures depend on: the rest is applied when the ball is drawn. The values of a material
// with layers are in its textures.
model::SurfaceMaterial baked_part(const model::SurfaceMaterial& m) {
    if (!m.layers.empty()) {
        return m;
    }
    model::SurfaceMaterial out;
    out.base_color = m.base_color;
    out.normal = m.normal;
    out.roughness = m.roughness;
    out.metallic = m.metallic;
    out.height = m.height;
    out.occlusion = m.occlusion;
    out.alpha = m.alpha;
    out.emission = m.emission;
    out.gloss = m.gloss;
    out.normal_directx = m.normal_directx;
    out.resolution = m.resolution;
    out.alpha_mode = m.alpha_mode;
    out.seamless = m.seamless;
    out.size_m[0] = m.size_m[0];
    out.size_m[1] = m.size_m[1];
    return out;
}

} // namespace

BallPreview::BallPreview(drivers::Renderer& renderer) : renderer_(renderer) {
    thread_ = std::thread([this] { work(); });
}

BallPreview::~BallPreview() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
    if (image_) {
        renderer_.destroy_ui_image(image_);
    }
}

void BallPreview::show(const model::SurfaceMaterial& material, materials::FileReader read,
                       materials::MaterialLookup lookup) {
    {
        const std::lock_guard lock(mutex_);
        job_ = Job{material, std::move(read), std::move(lookup)};
    }
    wake_.notify_one();
}

std::uint64_t BallPreview::image() {
    std::optional<Done> done;
    {
        const std::lock_guard lock(mutex_);
        done = std::exchange(done_, std::nullopt);
    }
    if (done) {
        problem_ = std::move(done->problem);
        if (done->image) {
            if (auto made = renderer_.create_ui_image(*done->image)) {
                if (image_) {
                    renderer_.destroy_ui_image(image_);
                }
                image_ = *made;
            }
        }
    }
    return image_;
}

void BallPreview::clear() {
    {
        std::unique_lock lock(mutex_);
        job_.reset();
        idle_.wait(lock, [this] { return !busy_; });
        done_.reset();
        forget_ = true;
    }
    if (image_) {
        renderer_.destroy_ui_image(image_);
        image_ = 0;
    }
    problem_.clear();
}

void BallPreview::work() {
    std::optional<model::SurfaceMaterial> baked;
    materials::TextureSet set;
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || job_; });
            if (stop_) {
                return;
            }
            job = std::move(*job_);
            job_.reset();
            busy_ = true;
            if (std::exchange(forget_, false)) {
                baked.reset();
            }
        }
        Done done;
        try {
            const model::SurfaceMaterial part = baked_part(job.material);
            if (!baked || !(*baked == part)) {
                baked.reset();
                auto made = materials::convert(job.material, job.read, job.lookup, kSide, 0, false);
                if (made) {
                    set = std::move(*made);
                    baked = part;
                } else {
                    set = {};
                    done.problem = made.error().message;
                }
            }
            if (!set.warnings.empty()) {
                done.problem = set.warnings.front();
            }
            done.image = materials::draw_ball(job.material, set, kSide);
        } catch (const std::exception& e) { // out of memory on a huge picture
            done.problem = e.what();
        }
        {
            const std::lock_guard lock(mutex_);
            done_ = std::move(done);
            busy_ = false;
        }
        idle_.notify_all();
    }
}

} // namespace oe::editor_app
