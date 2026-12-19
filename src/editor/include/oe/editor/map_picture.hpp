#pragma once
// Native minimaps fill the frame. The compatibility layout is the original 256 x 256 image (editor manual, "Making the radar picture";
// docs/editor-plan.md phase 4). The original's maker did it by hand in an image program: scale the
// top-down view to fit 210 x 150, sharpen, put it on a black canvas, extend that to 256 x 256
// anchored top-left, save as DXT1 without mipmaps next to the map. This module does those steps
// on pixels; the picture of the map itself comes from the renderer (apps/oe-editor).

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/image.hpp"

namespace oe::editor {

inline constexpr std::uint32_t kPictureSize = 256;
inline constexpr std::uint32_t kPictureFitWidth = 210, kPictureFitHeight = 150;

// How the rendered view is touched up; the defaults are the manual's (+20 brightness, +20 contrast,
// -60 saturation, sharpened). The values are in percent of the full range, 0 changing nothing.
struct PictureLook {
    float brightness = 20, contrast = 20, saturation = -60;
    bool sharpen = true;
};

// The size the picture is scaled to: as large as fits 210 x 150 with the source's proportions (at
// least 1 x 1).
void picture_fit(std::uint32_t source_width, std::uint32_t source_height, std::uint32_t& width, std::uint32_t& height);

// The picture of a source image: scaled to picture_fit() (box filter down, bilinear up), touched up,
// placed at the top left of a black 256 x 256 canvas. An invalid or empty source gives a black one.
model::Image make_picture(const model::Image& source, const PictureLook& look = {});

// Adjust a native render or import at its own resolution without changing its extent.
model::Image native_picture(const model::Image& source, const PictureLook& look = {});

// Accepted dimensions for native PNG and DDS output, including old padded pictures.
bool is_picture(const model::Image& image);

// The picture as a PNG (what the map folder keeps), and as the DXT1 file the game reads: no alpha,
// no mipmaps, same dimensions as the input.
Result<Bytes> picture_png(const model::Image& picture);
Result<Bytes> picture_dds(const model::Image& picture);

} // namespace oe::editor
