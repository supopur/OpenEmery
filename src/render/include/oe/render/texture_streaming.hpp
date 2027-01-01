#pragma once
// Which mip level of a texture the screen needs (docs/presentation.md "Texture streaming"): the
// renderer keeps only that level and the smaller ones on the GPU.

#include "oe/model/image.hpp"
#include "oe/model/texture.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace oe::render {

// Where the levels of a streamed texture come from. The small ones are always there; the large ones
// may have to be read again, so that they need no memory while the GPU does not want them.
class TextureSource {
  public:
    virtual ~TextureSource() = default;
    // Size, format and number of levels, without pixels.
    virtual const model::Texture& shape() const = 0;
    // The last levels, kept in memory (all of them for a small texture).
    virtual std::shared_ptr<const model::Texture> small() const = 0;
    // Starts to read all levels on another thread, if they are not there.
    virtual void prepare() = 0;
    // All levels, ready to be copied. Without `wait`: null while another thread reads them; ask again.
    // Null with `wait`: they can no longer be read. The source may forget them once they were given.
    virtual std::shared_ptr<const model::Texture> fetch(bool wait) = 0;
};
// A source that keeps all levels in memory.
std::shared_ptr<TextureSource> keep_texture(std::shared_ptr<const model::Texture> texture);

// The level at or before `level` that can be the first of a texture of its own: block-compressed
// ones need whole blocks.
std::uint32_t usable_texture_level(const model::Texture& texture, std::uint32_t level);
// Bytes of the levels from `first` on.
std::uint64_t texture_bytes_from(const model::Texture& texture, std::uint32_t first);
// The levels from `first` on as a texture of their own, sharing the pixels.
model::Texture texture_from_level(const std::shared_ptr<const model::Texture>& texture, std::uint32_t first);

// An RGBA8 picture with all its mip levels. Colours are averaged in linear light, alpha as it is.
// Pass false for linear data such as a mask. An invalid picture gives an empty texture.
model::Texture with_mips(const model::Image& image, bool color = true);

// First index of each glass triangle, in mesh order. Ignore isolated samples on cutout edges
// unless the author explicitly reserved alpha for opacity with a separate reflection mask.
std::vector<std::uint32_t> translucent_triangles(const RenderMesh& mesh, const Submesh& submesh,
                                                 const model::Texture& texture, bool explicit_opacity = false);

// Can an alpha test at one half discard anything of this texture: is a texel of any level below it?
// Much legacy data marks solid surfaces as alpha-tested; without holes they are drawn as opaque.
bool has_cutouts(const model::Texture& texture);

// Is the alpha of the top level anything but opaque, so that it can be a shine mask (AlphaReflection)?
// A texture that is opaque everywhere (a JPEG, a picture without alpha, DXT1) has none.
bool carries_shine_mask(const model::Texture& texture);

// Model units one repeat of the texture covers on a submesh: sqrt(area / area in UV). 0 if the
// submesh has no area in either.
float texture_world_size(const RenderMesh& mesh, const Submesh& submesh);

// The largest level worth having for a texture of `size` texels (its longer side) when one repeat
// of it covers `pixels` pixels of the screen: level `n` has size >> n texels, at least `pixels`.
std::uint32_t wanted_texture_level(std::uint32_t size, float pixels);

} // namespace oe::render
