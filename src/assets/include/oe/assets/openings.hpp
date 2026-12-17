#pragma once
// The openings of a model (windows, glass doors): where a burning room glows and where its flames
// and smoke come out (docs/presentation.md "Fire"), and which windows light up at night
// (docs/presentation.md "Lights", house windows). One finder for both: fire and night windows see
// the same openings. It moved here from the viewer so that the editor and the game client can
// use it.
//
// The original's buildings have no glass geometry: their windows are painted into the facade
// texture. So openings are found in the textures: regions of dark, neutral or cool glass that are
// roughly rectangular and set in a lighter wall. Each such region is then found on the model's
// near-vertical triangles through their texture coordinates, which gives its centre, the facade's
// outward normal and its size in the model's own frame. Mod models with real glass
// geometry are found the same way, as long as their glass is dark.

#include "oe/assets/assets.hpp"

#include "oe/core/math.hpp"

#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace oe::assets {

struct Opening {
    Vec3 center; // in the model's (object's) frame, on the facade
    Vec3 normal; // out of the model, horizontal, unit
    float width = 0, height = 0;
};

// A window in a texture, in texture coordinates (0..1, v down as the GPU samples).
struct TextureWindow {
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
};

class OpeningFinder {
  public:
    // The openings of a model part placed at `offset` in its object's frame.
    void add_part(const CpuModel& model, const Mat4& offset, std::vector<Opening>& out);
    // Merges openings found twice (a window split over two triangles).
    static void merge(std::vector<Opening>& openings);

    // The windows found in a texture (cached).
    const std::vector<TextureWindow>& windows(const CpuTexture& texture);

  private:
    std::unordered_map<const CpuTexture*, std::vector<TextureWindow>> cache_;
};

// One model of an object and where it sits in the object's own frame (a prototype's part).
struct OpeningPart {
    const CpuModel* model = nullptr;
    Mat4 offset;
};

// All the openings of one object.
struct ObjectOpenings {
    std::vector<Opening> list; // merged; none below the ground; at most `limit`
    Vec3 lo{0, 0, 0}, hi{0, 0, 0}; // bounds of the object's vertices, in its own frame
    bool ready = false;            // false: none of its models was there (try again later)
};

// Finds, merges and filters the openings of an object's parts: what a burning building and a lit
// night window both start from. Openings whose middle is within 10 units of the lowest vertex are
// dropped, and at most `limit` are kept.
ObjectOpenings find_object_openings(OpeningFinder& finder, std::span<const OpeningPart> parts,
                                    std::size_t limit = 256);

} // namespace oe::assets
